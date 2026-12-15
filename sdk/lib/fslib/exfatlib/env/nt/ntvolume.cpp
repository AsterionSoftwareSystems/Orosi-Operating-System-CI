/*
 * PROJECT:     Orosi exFAT File System Management
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NT volume environment of the exFAT provider: open, lock, raw I/O, fmifs callbacks
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <stdio.h>
#include <stdarg.h>

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#include <windef.h>
#include <winbase.h>
#define NTOS_MODE_USER
#include <ndk/iofuncs.h>
#include <ndk/kefuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/rtlfuncs.h>
#include <fmifs/fmifs.h>

#include "exfatcore.h"
#include "exfatlib.h"

/* The user-mode winioctl.h does not carry it (vfatlib defines it the same way). */
#ifndef FSCTL_ALLOW_EXTENDED_DASD_IO
#define FSCTL_ALLOW_EXTENDED_DASD_IO CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 32, METHOD_NEITHER, FILE_ANY_ACCESS)
#endif

namespace
{

struct NtVolume
{
    HANDLE Handle;
    PFMIFSCALLBACK Callback;
    ULONG Percent;
};

void Report(PFMIFSCALLBACK Callback, const char *Format, ...)
{
    if (!Callback)
        return;
    CHAR Text[256];
    va_list Args;
    va_start(Args, Format);
    _vsnprintf(Text, sizeof(Text) - 1, Format, Args);
    va_end(Args);
    Text[sizeof(Text) - 1] = ANSI_NULL;
    TEXTOUTPUT Out;
    Out.Lines = 1;
    Out.Output = Text;
    Callback(OUTPUT, 0, &Out);
}

void ReportCore(void *Context, const char *Text)
{
    Report(static_cast<NtVolume *>(Context)->Callback, "%s", Text);
}

void Progress(void *Context, unsigned Percent)
{
    NtVolume *Volume = static_cast<NtVolume *>(Context);
    if (!Volume->Callback || Percent <= Volume->Percent)
        return;
    Volume->Percent = Percent;
    Volume->Callback(PROGRESS, 0, &Volume->Percent);
}

int Transfer(void *Context, unsigned long long Sector, unsigned Count, void *Buffer, bool Write, unsigned SectorSize)
{
    NtVolume *Volume = static_cast<NtVolume *>(Context);
    IO_STATUS_BLOCK Iosb;
    LARGE_INTEGER Offset;
    Offset.QuadPart = static_cast<LONGLONG>(Sector * SectorSize);
    ULONG Length = Count * SectorSize;
    NTSTATUS Status = Write
        ? NtWriteFile(Volume->Handle, NULL, NULL, NULL, &Iosb, Buffer, Length, &Offset, NULL)
        : NtReadFile(Volume->Handle, NULL, NULL, NULL, &Iosb, Buffer, Length, &Offset, NULL);
    return (NT_SUCCESS(Status) && Iosb.Information == Length) ? 0 : -1;
}

/* The device table needs the sector size inside the context: one per volume. */
struct NtDevice
{
    EXFAT_DEVICE Device;
    NtVolume Volume;
};

int Read(void *Context, unsigned long long Sector, unsigned Count, void *Buffer)
{
    NtDevice *Dev = static_cast<NtDevice *>(Context);
    return Transfer(&Dev->Volume, Sector, Count, Buffer, false, Dev->Device.SectorSize);
}

int Write(void *Context, unsigned long long Sector, unsigned Count, const void *Buffer)
{
    NtDevice *Dev = static_cast<NtDevice *>(Context);
    return Transfer(&Dev->Volume, Sector, Count, const_cast<void *>(Buffer), true, Dev->Device.SectorSize);
}

int Sync(void *Context)
{
    NtDevice *Dev = static_cast<NtDevice *>(Context);
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status = NtFlushBuffersFile(Dev->Volume.Handle, &Iosb);
    /* A locked raw volume may not implement the flush; the writes were synchronous. */
    return (NT_SUCCESS(Status) || Status == STATUS_INVALID_DEVICE_REQUEST || Status == STATUS_NOT_SUPPORTED) ? 0 : -1;
}

void *Alloc(unsigned Size)
{
    return RtlAllocateHeap(RtlGetProcessHeap(), 0, Size);
}

void Free(void *Block)
{
    if (Block)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Block);
}

unsigned long FatTime(void)
{
    LARGE_INTEGER System, Local;
    TIME_FIELDS Fields;
    NtQuerySystemTime(&System);
    RtlSystemTimeToLocalTime(&System, &Local);
    RtlTimeToTimeFields(&Local, &Fields);
    if (Fields.Year < 1980)
        Fields.Year = 1980;
    if (Fields.Year > 2107)
        Fields.Year = 2107;
    ULONG Date = ((Fields.Year - 1980) << 9) | (Fields.Month << 5) | Fields.Day;
    ULONG Time = (Fields.Hour << 11) | (Fields.Minute << 5) | (Fields.Second / 2);
    return (Date << 16) | Time;
}

const EXFAT_ENV g_Env = { Alloc, Free, FatTime };

NTSTATUS Control(HANDLE Handle, ULONG Code, PVOID Out, ULONG OutLength, bool FileSystem)
{
    IO_STATUS_BLOCK Iosb;
    return FileSystem
        ? NtFsControlFile(Handle, NULL, NULL, NULL, &Iosb, Code, NULL, 0, Out, OutLength)
        : NtDeviceIoControlFile(Handle, NULL, NULL, NULL, &Iosb, Code, NULL, 0, Out, OutLength);
}

NTSTATUS OpenVolume(PUNICODE_STRING DriveRoot, ACCESS_MASK Access, PHANDLE Handle)
{
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Iosb;
    InitializeObjectAttributes(&Attributes, DriveRoot, 0, NULL, NULL);
    return NtOpenFile(Handle, Access | SYNCHRONIZE, &Attributes, &Iosb,
                      FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_SYNCHRONOUS_IO_ALERT);
}

/* Sector size and count of the opened volume: geometry, then the length the disk
 * stack reports (the whole partition once extended DASD I/O is allowed). */
NTSTATUS QueryGeometry(HANDLE Handle, PFMIFSCALLBACK Callback, EXFAT_DEVICE *Device)
{
    DISK_GEOMETRY Geometry;
    NTSTATUS Status = Control(Handle, IOCTL_DISK_GET_DRIVE_GEOMETRY, &Geometry, sizeof(Geometry), false);
    if (!NT_SUCCESS(Status))
    {
        Report(Callback, "Unable to query the drive geometry (status 0x%08lx)", Status);
        return Status;
    }
    Device->SectorSize = Geometry.BytesPerSector;

    GET_LENGTH_INFORMATION Length;
    Status = Control(Handle, IOCTL_DISK_GET_LENGTH_INFO, &Length, sizeof(Length), false);
    if (NT_SUCCESS(Status) && Length.Length.QuadPart > 0)
    {
        Device->SectorCount = static_cast<ULONGLONG>(Length.Length.QuadPart) / Device->SectorSize;
        return STATUS_SUCCESS;
    }

    PARTITION_INFORMATION_EX Partition;
    Status = Control(Handle, IOCTL_DISK_GET_PARTITION_INFO_EX, &Partition, sizeof(Partition), false);
    if (NT_SUCCESS(Status) && Partition.PartitionLength.QuadPart > 0)
    {
        Device->SectorCount = static_cast<ULONGLONG>(Partition.PartitionLength.QuadPart) / Device->SectorSize;
        return STATUS_SUCCESS;
    }

    Device->SectorCount = static_cast<ULONGLONG>(Geometry.Cylinders.QuadPart) *
                          Geometry.TracksPerCylinder * Geometry.SectorsPerTrack;
    if (Device->SectorCount == 0)
    {
        Report(Callback, "Unable to determine the volume size (status 0x%08lx)", Status);
        return STATUS_INVALID_DEVICE_REQUEST;
    }
    return STATUS_SUCCESS;
}

} // namespace

extern "C"
BOOLEAN
NTAPI
ExfatFormat(
    _In_ PUNICODE_STRING DriveRoot,
    _In_ PFMIFSCALLBACK Callback,
    _In_ BOOLEAN QuickFormat,
    _In_ BOOLEAN BackwardCompatible,
    _In_ MEDIA_TYPE MediaType,
    _In_ PUNICODE_STRING Label,
    _In_ ULONG ClusterSize)
{
    UNREFERENCED_PARAMETER(BackwardCompatible);
    UNREFERENCED_PARAMETER(MediaType);

    NtDevice Dev = {};
    Dev.Device.Context = &Dev;
    Dev.Device.Read = Read;
    Dev.Device.Write = Write;
    Dev.Device.Sync = Sync;
    Dev.Volume.Callback = Callback;

    NTSTATUS Status = OpenVolume(DriveRoot, FILE_GENERIC_READ | FILE_GENERIC_WRITE, &Dev.Volume.Handle);
    if (!NT_SUCCESS(Status))
    {
        Report(Callback, "Unable to open the volume (status 0x%08lx)", Status);
        return FALSE;
    }

    Status = Control(Dev.Volume.Handle, FSCTL_LOCK_VOLUME, NULL, 0, true);
    if (!NT_SUCCESS(Status))
    {
        Report(Callback, "Unable to lock the volume (status 0x%08lx)", Status);
        NtClose(Dev.Volume.Handle);
        return FALSE;
    }

    /* The mounted file system may expose only its old boot-sector size; raw
     * access to the whole partition comes from the disk stack. RawFS and file
     * systems that already expose the full device need not implement it. */
    Status = Control(Dev.Volume.Handle, FSCTL_ALLOW_EXTENDED_DASD_IO, NULL, 0, true);
    if (!NT_SUCCESS(Status) && Status != STATUS_INVALID_PARAMETER &&
        Status != STATUS_INVALID_DEVICE_REQUEST && Status != STATUS_NOT_SUPPORTED)
    {
        Report(Callback, "Unable to enable raw access to the whole volume (status 0x%08lx)", Status);
        Control(Dev.Volume.Handle, FSCTL_UNLOCK_VOLUME, NULL, 0, true);
        NtClose(Dev.Volume.Handle);
        return FALSE;
    }

    BOOLEAN Success = FALSE;
    if (NT_SUCCESS(QueryGeometry(Dev.Volume.Handle, Callback, &Dev.Device)))
    {
        EXFAT_FORMAT_OPTIONS Options = {};
        Options.ClusterBytes = ClusterSize;
        Options.ZeroFill = !QuickFormat;
        if (Label && Label->Buffer && Label->Length)
        {
            Options.Label = reinterpret_cast<const unsigned short *>(Label->Buffer);
            Options.LabelLength = Label->Length / sizeof(WCHAR);
        }
        if (Options.LabelLength > EXFAT_LABEL_MAX)
            Report(Callback, "The volume label is longer than %u characters", EXFAT_LABEL_MAX);
        else
        {
            EXFAT_RESULT Result = ExfatCoreFormat(&Dev.Device, &g_Env, &Options, Progress, ReportCore, &Dev.Volume);
            if (Result == EXFAT_OK)
                Success = TRUE;
            else
                Report(Callback, "Unable to write the exFAT structures: %s", ExfatResultText(Result));
        }
    }

    /* Let the file system see the new volume: dismount, then release the lock. */
    Control(Dev.Volume.Handle, FSCTL_DISMOUNT_VOLUME, NULL, 0, true);
    Control(Dev.Volume.Handle, FSCTL_UNLOCK_VOLUME, NULL, 0, true);
    NtClose(Dev.Volume.Handle);
    return Success;
}

extern "C"
BOOLEAN
NTAPI
ExfatChkdsk(
    _In_ PUNICODE_STRING DriveRoot,
    _In_ PFMIFSCALLBACK Callback,
    _In_ BOOLEAN FixErrors,
    _In_ BOOLEAN Verbose,
    _In_ BOOLEAN CheckOnlyIfDirty,
    _In_ BOOLEAN ScanDrive,
    _In_opt_ PVOID pUnknown1,
    _In_opt_ PVOID pUnknown2,
    _In_opt_ PVOID pUnknown3,
    _In_opt_ PVOID pUnknown4,
    _Out_ PULONG ExitStatus)
{
    UNREFERENCED_PARAMETER(CheckOnlyIfDirty);
    UNREFERENCED_PARAMETER(ScanDrive);
    UNREFERENCED_PARAMETER(pUnknown1);
    UNREFERENCED_PARAMETER(pUnknown2);
    UNREFERENCED_PARAMETER(pUnknown3);
    UNREFERENCED_PARAMETER(pUnknown4);

    *ExitStatus = static_cast<ULONG>(STATUS_DISK_CORRUPT_ERROR);

    NtDevice Dev = {};
    Dev.Device.Context = &Dev;
    Dev.Device.Read = Read;
    Dev.Device.Write = Write;
    Dev.Device.Sync = Sync;
    Dev.Volume.Callback = Callback;

    /* Read-only verification; exFAT repair is not implemented yet. */
    NTSTATUS Status = OpenVolume(DriveRoot, FILE_GENERIC_READ, &Dev.Volume.Handle);
    if (!NT_SUCCESS(Status))
    {
        Report(Callback, "Unable to open the volume (status 0x%08lx)", Status);
        return FALSE;
    }
    if (FixErrors)
        Report(Callback, "exFAT repair is not available; the volume is checked without changes.");

    BOOLEAN Success = FALSE;
    if (NT_SUCCESS(QueryGeometry(Dev.Volume.Handle, Callback, &Dev.Device)))
    {
        Report(Callback, "The type of the file system is EXFAT.");
        EXFAT_CHECK_INFO Info;
        EXFAT_RESULT Result = ExfatCoreCheck(&Dev.Device, &g_Env, &Info, ReportCore, &Dev.Volume);
        if (Result == EXFAT_OK)
        {
            if (Info.LabelLength)
            {
                CHAR Label[EXFAT_LABEL_MAX + 1];
                for (unsigned i = 0; i < Info.LabelLength; i++)
                    Label[i] = Info.Label[i] < 0x80 ? static_cast<CHAR>(Info.Label[i]) : '?';
                Label[Info.LabelLength] = ANSI_NULL;
                Report(Callback, "Volume label is %s.", Label);
            }
            Report(Callback, "Volume Serial Number is %04lX-%04lX", Info.VolumeSerial >> 16, Info.VolumeSerial & 0xFFFF);
            if (Verbose)
                Report(Callback, "%u entries in the root directory.", Info.RootEntries);
            ULONGLONG ClusterKb = Info.ClusterBytes / 1024;
            Report(Callback, "%I64u KB total disk space.", Info.TotalClusters * ClusterKb);
            Report(Callback, "%I64u KB in %I64u allocation units.",
                   (Info.TotalClusters - Info.FreeClusters) * ClusterKb, Info.TotalClusters - Info.FreeClusters);
            Report(Callback, "%I64u KB available on disk.", Info.FreeClusters * ClusterKb);
            Report(Callback, "%u bytes in each allocation unit.", Info.ClusterBytes);
            Report(Callback, "%I64u total allocation units on disk.", Info.TotalClusters);
            Report(Callback, "%I64u allocation units available on disk.", Info.FreeClusters);
            *ExitStatus = STATUS_SUCCESS;
            Success = TRUE;
        }
        else
            Report(Callback, "The volume check failed: %s", ExfatResultText(Result));
    }

    NtClose(Dev.Volume.Handle);
    return Success;
}
