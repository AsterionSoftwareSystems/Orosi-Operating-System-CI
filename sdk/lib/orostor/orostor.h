/*
 * PROJECT:     Orosi storage core library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Read-only model of disks, partitions and volumes for Disk Utility and diskpart
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#pragma once

#include <windef.h>
#include <winbase.h>
#include <winioctl.h>
#include <ntddstor.h>

#include <string>
#include <vector>

namespace orostor
{

/* Why a field has no value: the UI shows "Not available" with the contract, never a guess */
enum class Avail : UCHAR
{
    Ok,
    NotSupported,   /* the driver/stack does not implement the contract */
    AccessDenied,   /* needs an elevated handle */
    NoMedia,
    Failed          /* the contract exists but the call failed; Error holds the Win32 code */
};

template <class T>
struct Field
{
    Avail State = Avail::NotSupported;
    T Value{};
    DWORD Error = ERROR_NOT_SUPPORTED;
    const wchar_t *Contract = L"";  /* the IOCTL/API that would supply it */

    bool Ok() const { return State == Avail::Ok; }
    void Set(const T &v) { Value = v; State = Avail::Ok; Error = ERROR_SUCCESS; }
    void Fail(DWORD err, const wchar_t *contract);
};

Avail AvailFromError(DWORD err);

template <class T>
inline void Field<T>::Fail(DWORD err, const wchar_t *contract)
{
    Error = err;
    State = AvailFromError(err);
    Contract = contract;
}

enum class DeviceClass : UCHAR { Internal, External, Optical, Virtual };

enum class PartKind : UCHAR
{
    Data, Esp, Msr, Recovery, LdmMetadata, LdmData, Extended, Other,
    Free            /* unallocated region synthesised from the layout, not an entry */
};

enum VolumeRole : ULONG
{
    RoleNone     = 0,
    RoleBoot     = 0x01,  /* holds the Windows directory */
    RoleSystem   = 0x02,  /* Setup\SystemPartition, else the ESP (GPT) / active partition (MBR) of the boot disk */
    RolePageFile = 0x04,  /* a paging file is open on it (SystemPageFileInformation) */
    RoleRecovery = 0x08,
    RoleUnknown  = 0x10,  /* a role lookup failed for this volume: treat as protected */
};

/* A volume with any of these roles is never offered for a destructive change. ESP, MSR and
   recovery partitions are protected by PartKind as well, with or without a volume. */
static const ULONG ProtectedRoles = RoleBoot | RoleSystem | RolePageFile | RoleRecovery | RoleUnknown;

/* What identifies a disk across refreshes; re-checked before any write */
struct DiskIdentity
{
    std::wstring InstanceId;
    std::wstring InterfacePath;
    ULONG Number = (ULONG)-1;
    PARTITION_STYLE Style = PARTITION_STYLE_RAW;
    GUID GptId{};
    ULONG MbrSignature = 0;
    ULONGLONG Size = 0;
    std::wstring Serial;
};

bool SameDevice(const DiskIdentity &a, const DiskIdentity &b);

struct Partition
{
    PartKind Kind = PartKind::Other;
    ULONG Number = 0;           /* 0 for free regions */
    ULONGLONG Offset = 0;
    ULONGLONG Length = 0;
    GUID Type{};
    GUID Id{};
    ULONGLONG GptAttributes = 0;
    UCHAR MbrType = 0;
    bool BootIndicator = false;
    bool InExtended = false;    /* free region inside an MBR extended container */
    std::wstring Name;
    int Volume = -1;            /* index into Snapshot::Volumes */
};

struct Disk
{
    DiskIdentity Id;
    DeviceClass Class = DeviceClass::Internal;
    bool IsOptical = false;
    std::wstring FriendlyName;
    std::wstring Vendor, Product, Revision;
    STORAGE_BUS_TYPE Bus = BusTypeUnknown;
    bool RemovableMedia = false;
    Field<bool> MediaPresent;
    Field<bool> Hotplug;            /* IOCTL_STORAGE_GET_HOTPLUG_INFO DeviceHotplug */
    Field<bool> Writable;           /* IOCTL_DISK_IS_WRITABLE */
    Field<ULONGLONG> Attributes;    /* DISK_ATTRIBUTE_OFFLINE / _READ_ONLY */
    ULONG LogicalSector = 0;
    Field<ULONG> PhysicalSector;
    Field<ULONG> AlignmentOffset;
    Field<bool> SeekPenalty;
    Field<bool> Trim;
    Field<bool> LayoutRead;
    ULONGLONG UsableStart = 0;
    ULONGLONG UsableEnd = 0;
    std::vector<Partition> Parts;   /* by offset; free regions and MBR containers included */
    bool SuperFloppy = false;       /* no partition table: one volume over the whole medium */
};

struct Extent
{
    ULONG Disk = 0;
    ULONGLONG Offset = 0;
    ULONGLONG Length = 0;
};

struct Volume
{
    std::wstring GuidPath;          /* \\?\Volume{...}\ */
    std::vector<std::wstring> MountPoints;
    std::vector<Extent> Extents;
    bool ExtentsKnown = false;      /* extents read, or an optical volume identified */
    Field<bool> Mounted;            /* a file system answered GetVolumeInformation */
    std::wstring Label;
    std::wstring FileSystem;
    DWORD Serial = 0;
    DWORD FsFlags = 0;
    Field<ULONGLONG> Capacity;
    Field<ULONGLONG> Free;
    ULONG Roles = RoleNone;
    int OpticalDisk = -1;           /* volume of an optical drive: index into Disks */
    bool Unmounted = false;         /* no paths, and Unmount recorded the ones it had */
};

/* A device the snapshot could not read; shown in the UI, never dropped silently */
struct Issue
{
    std::wstring Path;
    const wchar_t *Contract;
    DWORD Error;
};

struct Snapshot
{
    std::vector<Disk> Disks;        /* sorted by class, then number */
    std::vector<Volume> Volumes;
    std::vector<Issue> Issues;

    int FindDisk(ULONG number, bool optical) const;
    void Swap(Snapshot &other)  /* cheap hand-over: our STLport has no std::move */
    {
        Disks.swap(other.Disks);
        Volumes.swap(other.Volumes);
        Issues.swap(other.Issues);
    }
};

HRESULT Enumerate(Snapshot &out);

/* Change verbs re-identify only their target: the one disk (by instance id, checked with
   SameDevice) and the volumes on it, with roles. ERROR_DEV_NOT_EXIST when it changed. */
HRESULT EnumerateTarget(const DiskIdentity &id, Snapshot &out);

/* The change happened but the read-back does not show it: never reported as success */
#define ORO_E_NOT_CONFIRMED MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x0201)
/* Refused: the volume has a protected role (boot, system, page file, recovery, unknown) */
#define ORO_E_PROTECTED     MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x0202)
/* A letter change failed and the old letter could not be put back: the volume has none */
#define ORO_E_LETTER_LOST   MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x0203)

/* A volume as the client saw it */
struct VolumeTarget
{
    DiskIdentity Disk;
    std::wstring GuidPath;
    ULONGLONG Offset = 0;       /* its partition's offset on Disk */
};

/* Non-destructive changes (no broker confirmation window). Each re-identifies the
   target, checks it, acts, and reads the result back. */
HRESULT SetLabel(const VolumeTarget &target, const std::wstring &label);
HRESULT AssignLetter(const VolumeTarget &target, wchar_t letter);   /* refused on protected volumes */
HRESULT RemoveLetter(const VolumeTarget &target, wchar_t letter);   /* refused on protected volumes */
/* ---- Destructive changes: propose, confirm in the broker's window, execute ---- */

#define ORO_E_CHANGED       MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x0204)   /* layout revision differs */
#define ORO_E_IN_USE        MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x0205)   /* the volume cannot be locked */
#define ORO_E_PARTIAL_LETTER MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x0206)  /* created + formatted, letter not assigned */
#define ORO_E_PARTIAL_MOUNTS MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x0207)  /* not deleted; mount points not all restored */
#define ORO_E_VOLUME_PENDING MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x0208)  /* partition created, volume not visible yet */
#define ORO_E_PARTIAL_ERASE  MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x0209)  /* disk erased, the new volume failed */
#define ORO_E_ERASE_UNINITIALIZED MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x020A)  /* old table removed, no new one */
#define ORO_E_NOT_MOUNTED    MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x020B)  /* unmount: the volume has no access path */
#define ORO_E_MOUNTED        MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x020C)  /* mount: the volume already has one */
#define ORO_E_FOLDER         MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x020D)  /* a mount folder must be an empty NTFS folder */
#define ORO_E_VETOED         MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x020E)  /* eject: the system refused the removal */
#define ORO_E_HAS_LETTER     MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x020F)  /* add a letter: the volume has one; change it */
#define ORO_E_PARTIAL_RESTORE MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x0210) /* mounted; some recorded folders not restored */
#define ORO_E_IMAGE_TOO_BIG  MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x0211)  /* the image is larger than its target */
#define ORO_E_IMAGE_ON_TARGET MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x0212) /* the image file lives on the disk being imaged or restored */
#define ORO_E_IMAGE_FORMAT   MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x0213)  /* not raw and not a VHDX this build can use (parent, dirty log, unknown required part) */
#define ORO_E_IMAGE_HANDLE   MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x0214)  /* the image handle is not a plain file with the access the verb needs */
#define ORO_E_PARTIAL_IMAGE_RESTORE MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x0215) /* the restore stopped after the first write: the target is unusable; ImageResult says how far */

/* Changes whenever the partition table (or the disk's GPT GUID / MBR signature) changes */
ULONGLONG LayoutRevision(const Disk &disk);

/* Unmount / Mount act on the volume at Offset; the *All kinds on every eligible volume of the
   disk and are refused on a disk with a protected volume (mountvol /p, then re-assign) */
enum class ChangeKind : ULONG { DeletePartition = 1, CreateVolume = 2, FormatVolume = 3, EraseDisk = 4, InitializeDisk = 5,
                                UnmountVolume = 6, MountVolume = 7, UnmountAll = 8, MountAll = 9,
                                AddPath = 10, RemovePath = 11, ChangePath = 12, EjectDisk = 13,
                                RestoreImage = 14 };
static const ULONG ChangeKindLast = 14;

struct ChangeRequest
{
    ChangeKind Kind = ChangeKind::DeletePartition;
    DiskIdentity Disk;
    ULONGLONG Revision = 0;     /* LayoutRevision the user looked at */
    ULONGLONG Offset = 0;       /* the partition, or the start of the free region */
    ULONGLONG Length = 0;       /* CreateVolume: bytes, rounded down to 1 MiB */
    std::wstring FileSystem;    /* NTFS or FAT32 */
    std::wstring Label;
    wchar_t Letter = 0;         /* CreateVolume: letter to assign, 0 = none */
    bool Quick = true;
    PARTITION_STYLE Style = PARTITION_STYLE_GPT;    /* EraseDisk / InitializeDisk: the new table */
    std::wstring Path;          /* AddPath / RemovePath: "E:\\" or an empty NTFS folder; ChangePath: the old
                                   letter's root, Letter the new one */
    HANDLE Image = NULL;        /* RestoreImage: the image file, opened for reading by the caller. Length 0 =
                                   the whole disk; else Offset/Length name the partition. The window's image
                                   name is taken from the handle itself, never from Path or other client text */
};

struct ProposalRegion
{
    ULONGLONG Length;
    int Color;                  /* PartColor slot, -1 free */
    bool Affected;
};

/* What the confirmation window shows; built by the side that executes */
struct Proposal
{
    std::wstring Device;        /* model, capacity, bus, serial suffix, disk number */
    std::wstring ConfirmText;   /* what the user must type */
    std::vector<ProposalRegion> Regions;
    std::vector<std::wstring> Lost;     /* volumes whose data goes */
    std::vector<std::wstring> Paths;    /* unmount / mount: each volume and the paths it loses or gets */
    ULONGLONG AffectedBytes = 0;
    ULONGLONG ImageBytes = 0;   /* RestoreImage: what the image holds; the rest of the target is left as it is.
                                   Paths[0] = "name · size · format" for the window */
};

/* Re-identifies the target, refuses protected, changed or invalid requests (before any
   window), and describes the change. */
HRESULT ProposeChange(const ChangeRequest &request, Proposal &out);
/* Re-validates and performs the change, then reads it back. Never call without a fresh
   confirmation of the same request. EraseDisk / InitializeDisk give the disk a new GPT GUID or
   MBR signature: the new identity comes back in rekeyed. */
HRESULT ExecuteChange(const ChangeRequest &request, DiskIdentity *rekeyed = nullptr);

/* NTFS and FAT32 always; exFAT when the system has its formatter (uexfat.dll) */
bool FormatterAvailable(const wchar_t *fileSystem);

/* ---- First Aid: verify (read-only) ---- */

struct VerifyResult
{
    bool Completed = false;     /* the checker ran to the end */
    bool Clean = false;         /* ...and reported success */
    DWORD Status = 0;           /* the checker's final status (NTSTATUS from the ulib) */
    Field<bool> Dirty;          /* FSCTL_IS_VOLUME_DIRTY before the check */
    std::wstring FileSystem;
    std::vector<std::wstring> Lines;    /* the checker's own output, verbatim */
    bool TempLetter = false;    /* a temporary drive letter was used and removed */
    bool InUse = false;         /* the volume had open handles while it was checked; probed with a
                                   FSCTL_LOCK_VOLUME released at once, which writes nothing */
    bool SystemVolume = false;  /* boot or system role: repair needs the boot-time check */
};

/* Read-only check through fmifs Chkdsk (CorrectErrors = FALSE); ChkdskEx, which would give
   structured results and /scan, is a stub in Orosi (CONTRACTS 7). NTFS and FAT only. */
HRESULT VerifyVolume(const VolumeTarget &target, VerifyResult &out);
/* Drops temporary drive letters a crashed run left on volumes (elevated; broker start) */
void SweepTempLetters();

/* Validates the new letter and the volume before removing the old one; puts the old letter
   back if the new one fails (ORO_E_LETTER_LOST if that fails too); never undoes after
   ORO_E_NOT_CONFIRMED */
HRESULT ChangeLetter(const VolumeTarget &target, wchar_t oldLetter, wchar_t newLetter);

/* Disk-level protection: a protected PartKind (ESP, MSR, recovery) or a volume with a
   protected role anywhere on the disk, including volumes that only extend onto it */
bool DiskHasProtected(const Snapshot &snap, size_t disk);
bool PartIsProtected(const Snapshot &snap, const Partition &part);

struct NvmeHealth
{
    UCHAR CriticalWarning;
    UCHAR AvailableSpare;
    UCHAR SpareThreshold;
    UCHAR PercentageUsed;
    ULONGLONG PowerOnHours;
    ULONGLONG UnsafeShutdowns;
    ULONGLONG MediaErrors;
};

struct AtaSmart
{
    bool ThresholdExceeded;
    ULONGLONG PowerOnHours;     /* attribute 9 raw, ~0 when absent */
    ULONGLONG Reallocated;      /* attribute 5 */
    ULONGLONG Pending;          /* attribute 197 */
};

struct Health
{
    Field<LONG> TemperatureC;
    Field<LONG> TemperatureWarnC;
    Field<bool> PredictFailure;     /* IOCTL_STORAGE_PREDICT_FAILURE */
    Field<NvmeHealth> Nvme;         /* NVMe SMART/Health log page 2 */
    Field<AtaSmart> Smart;          /* ATA SMART (elevated handle) */
};

/* Unelevated callers get what Win11 allows on a zero-access handle; the rest is AccessDenied */
HRESULT QueryHealth(const Disk &disk, Health &out);

/* Pure helpers (no I/O), exported for tests */
PartKind GptKind(const GUID &type);
PartKind MbrKind(UCHAR type);
DeviceClass Classify(STORAGE_BUS_TYPE bus, bool removableMedia, bool hotplug, bool optical);
void AddFreeRegions(std::vector<Partition> &parts, ULONGLONG usableStart, ULONGLONG usableEnd, ULONGLONG align);
bool ParseNvmeHealthLog(const BYTE *log, SIZE_T size, NvmeHealth &out);
bool ParseSmartAttributes(const BYTE *data, SIZE_T size, AtaSmart &out);
/* A disk serial for display. Exactly 40 hex digits is the undecoded IDENTIFY form (hex of
   byte-swapped ASCII): decoded, swapped, trimmed. Anything else is taken as text, trimmed.
   False when the result is empty or unprintable. */
bool DisplaySerial(const std::wstring &raw, std::wstring &out);

/* NT paging-file name -> how to find its volume: a drive root (key "C:"), a volume GUID path
   (key "Volume{...}") or an NT device (key "\Device\HarddiskVolume2"). False if none applies. */
enum class PathKind { DriveRoot, VolumeGuid, NtDevice };
bool ParsePageFileName(const std::wstring &nt, PathKind &kind, std::wstring &key);

/* Device arrival/removal for disks, optical drives and volumes. The callback runs on a
   system thread; coalesce and re-Enumerate there. Letters assigned by Mount Manager raise
   no interface event, so a UI also keeps WM_DEVICECHANGE. */
typedef void (CALLBACK *ChangeCallback)(void *context);

class Watcher
{
public:
    Watcher() = default;
    ~Watcher();
    Watcher(const Watcher &) = delete;
    Watcher &operator=(const Watcher &) = delete;

    HRESULT Start(ChangeCallback callback, void *context);
    void Stop();    /* never from inside the callback */

    ChangeCallback Callback = nullptr;
    void *Context = nullptr;

private:
    void *Handles[3] = {};
};

/* ---- Image files: raw and VHDX ([MS-VHDX] 8.0) through our own reader and writer ---- */

enum class ImageFormat : ULONG { Raw = 1, VhdxFixed = 2, VhdxDynamic = 3 };

/* What an image file is. For a VHDX, HasParent and LogDirty come back set rather than failing,
   so a UI can say why the file cannot be restored from. */
struct ImageInfo
{
    ImageFormat Format = ImageFormat::Raw;
    ULONGLONG VirtualSize = 0;      /* raw: the file size */
    ULONG LogicalSector = 512;
    ULONG PhysicalSector = 512;
    ULONG BlockSize = 0;            /* VHDX payload block */
    GUID VirtualDiskId{};
    bool HasParent = false;         /* differencing disk: not supported */
    bool LogDirty = false;          /* LogGuid set: needs a log replay by Win11 / Hyper-V first */
    ULONG RawSector = 0;            /* raw disk image: the sector size its GPT implies (protective MBR + "EFI PART" at
                                       512 or 4096); 0 when the image carries no GPT */
};

/* Raw file (size must be a multiple of 512) or VHDX; ORO_E_IMAGE_FORMAT otherwise */
HRESULT ProbeImage(HANDLE file, ImageInfo &out);

struct VhdxParams
{
    ULONGLONG VirtualSize = 0;      /* multiple of LogicalSector, at most 64 TiB */
    ULONG BlockSize = 32u << 20;    /* power of two, 1 MiB..256 MiB (Hyper-V's dynamic default is 32 MiB) */
    ULONG LogicalSector = 512;      /* 512 or 4096 */
    ULONG PhysicalSector = 4096;    /* 512 or 4096 */
    bool Fixed = false;             /* LeaveBlocksAllocated: every block present up front */
};

/* One VHDX file, written or read through a caller-owned handle (not closed here). A file being
   written has no signature or headers until Finish(): a cancelled or crashed write never leaves a
   mountable file behind. Not for differencing disks. */
class VhdxFile
{
public:
    VhdxFile();
    ~VhdxFile();
    VhdxFile(const VhdxFile &) = delete;
    VhdxFile &operator=(const VhdxFile &) = delete;

    HRESULT Create(HANDLE file, const VhdxParams &params);  /* lays the file out; file must be empty */
    HRESULT Open(HANDLE file);          /* refuses HasParent, LogDirty, unknown required regions or items */
    HRESULT Write(ULONGLONG offset, const void *data, ULONG length);  /* sector aligned; allocates blocks */
    HRESULT Read(ULONGLONG offset, void *data, ULONG length);         /* zeros where nothing is stored */
    HRESULT Finish();                   /* metadata, BAT, region tables, headers, identifier, flush */

    const ImageInfo &Info() const { return I; }
    ULONG BlockCount() const { return Blocks; }
    ULONG BlockState(ULONG block) const;                /* VHDX_PAYLOAD_BLOCK_* */
    ULONGLONG BlockFileOffset(ULONG block) const;       /* 0 when not stored */
    ULONG BatIndex(ULONG block) const { return block + block / ChunkRatio; }   /* sector-bitmap entries interleaved */
    ULONG BatEntries() const { return Blocks + (Blocks ? (Blocks - 1) / ChunkRatio : 0); }
    ULONGLONG BatOffset() const { return BatAt; }
    ULONGLONG MetadataOffset() const { return MetaAt; }
    ULONGLONG FileBytes() const;        /* current end of file */

private:
    HANDLE File;
    ImageInfo I;
    std::vector<ULONGLONG> Bat;         /* every entry, payload and sector bitmap */
    ULONG Blocks = 0;
    ULONG ChunkRatio = 1;
    ULONGLONG BatAt = 0, BatBytes = 0, MetaAt = 0, NextFree = 0;
    GUID FileWriteGuid{}, DataWriteGuid{};
    bool Writing = false;
    bool Finished = false;

    HRESULT Allocate(ULONG block);
};

/* CRC-32C (Castagnoli), as the VHDX headers and region tables use it; exported for tests */
ULONG VhdxCrc32c(const void *data, SIZE_T length);

/* ---- Image engine (IMAGES.md): create an image of a disk or partition, restore one, verify ---- */

struct ImageOptions
{
    ImageFormat Format = ImageFormat::VhdxDynamic;
    bool SkipUnused = true;         /* NTFS/FAT: FSCTL_GET_VOLUME_BITMAP decides; other file systems copy whole */
    bool VerifyAfter = false;       /* read the written image back and compare its hash */
    ULONG BlockSize = 32u << 20;    /* VHDX payload block */
};

struct ImageSource                  /* a disk (Length 0) or one partition on it */
{
    DiskIdentity Disk;
    ULONGLONG Revision = 0;         /* LayoutRevision the user looked at */
    ULONGLONG Offset = 0;
    ULONGLONG Length = 0;
};

enum ImagePhase : ULONG { ImagePhaseLock = 1, ImagePhaseBitmap = 2, ImagePhaseCopy = 3, ImagePhaseVerify = 4, ImagePhaseFinish = 5 };

struct ImageProgress
{
    ULONGLONG Total = 0;            /* bytes to process */
    ULONGLONG Done = 0;
    ULONGLONG Written = 0;          /* bytes stored (less than Done when unused space is skipped) */
    ULONG Phase = 0;                /* ImagePhase */
};

struct ImageResult
{
    ULONGLONG Bytes = 0;            /* source bytes covered */
    ULONGLONG Written = 0;
    BYTE Sha256[32] = {};           /* of the image's logical contents: skipped space hashes as zeros */
    bool Verified = false;          /* a verify pass ran and matched */
    bool Consistent = true;         /* every source volume was locked for the copy (always, today) */
    ULONGLONG ErrorOffset = ~0ull;  /* device offset of the failed or differing byte, when one is known */
    HRESULT Underlying = S_OK;      /* ORO_E_PARTIAL_IMAGE_RESTORE / ORO_E_NOT_CONFIRMED: the error underneath */
    bool Touched = false;           /* at least one write to the device was issued (its first sectors may have landed) */
    bool IdsRegenerated = false;    /* disk restore: the image's disk and partition ids were in use by an attached disk */
    bool BackupGptMoved = false;    /* disk restore onto a larger disk: the backup GPT was rewritten at the real end */
};

/* Called between chunks; return false to cancel (HRESULT_FROM_WIN32(ERROR_CANCELLED)) */
typedef bool (CALLBACK *ImageProgressFn)(const ImageProgress &progress, void *context);

/* Which 1 MiB granules of a device range hold data. Empty Bits = everything is used. */
struct UsedMap
{
    static const ULONG Granule = 1u << 20;
    ULONGLONG Base = 0;
    ULONGLONG Length = 0;
    std::vector<BYTE> Bits;

    void Init(ULONGLONG base, ULONGLONG length, bool used);
    bool Used(ULONGLONG offset) const;
    void Mark(ULONGLONG offset, ULONGLONG length, bool used);
    ULONGLONG UsedBytes() const;
};

/* FSCTL_GET_VOLUME_BITMAP on a volume handle: its range in map is cleared, then the allocated
   clusters are marked. A file system without the FSCTL leaves the map untouched (Win32 error). */
HRESULT ReadVolumeBitmap(HANDLE volume, ULONG clusterBytes, ULONGLONG volumeOffsetOnDisk, UsedMap &map);

/* The engines on opened handles (no identity checks here; the tests use plain files as disks).
   device: unbuffered reads need sector-aligned offsets, which the range guarantees. */
HRESULT WriteImage(HANDLE device, ULONGLONG offset, ULONGLONG length, ULONG logicalSector, ULONG physicalSector,
                   const UsedMap *used, HANDLE image, const ImageOptions &options, ImageProgressFn cb, void *ctx, ImageResult &out);
/* The image's contents onto the device range (blocks a VHDX does not store are written as zeros);
   refuses an image larger than the range, a 4Kn/512 mismatch, a parent or a dirty log */
HRESULT WriteDevice(HANDLE image, HANDLE device, ULONGLONG offset, ULONGLONG length, ULONG logicalSector,
                    ImageProgressFn cb, void *ctx, ImageResult &out);
/* Stored blocks against the device; ORO_E_NOT_CONFIRMED with ErrorOffset at the first difference */
HRESULT CompareImage(HANDLE image, HANDLE device, ULONGLONG offset, ULONGLONG length, ULONG logicalSector,
                     ImageProgressFn cb, void *ctx, ImageResult &out);
HRESULT HashImage(HANDLE image, ImageProgressFn cb, void *ctx, BYTE sha256[32]);   /* logical contents, as WriteImage hashes them */
HRESULT HashFile(HANDLE file, ImageProgressFn cb, void *ctx, BYTE sha256[32]);     /* the bytes of a file */
HRESULT CheckImageFits(HANDLE image, ULONGLONG targetLength, ULONG logicalSector, ImageInfo &info);
HRESULT CreateBlankVhdx(HANDLE file, ULONGLONG size, bool fixed, ULONG logicalSector, ULONG physicalSector);

/* A plain file (not a directory, reparse point, volume or device) whose granted access
   covers the verb: read for restore/verify, read + write for create. ORO_E_IMAGE_HANDLE otherwise. */
HRESULT CheckImageHandle(HANDLE file, bool forWrite);
/* The file lives on a volume with an extent on one of the snapshot's disks */
bool ImageOnVolumes(HANDLE file, const Snapshot &snap);

/* By identity (the broker). Create: re-identifies and checks the revision, refuses protected
   sources and an image on the source disk (ORO_E_IMAGE_ON_TARGET), locks every volume on the
   range (ORO_E_IN_USE: nothing is copied), reads the bitmaps, copies through the disk handle. */
HRESULT CreateImage(const ImageSource &source, HANDLE image, const ImageOptions &options, ImageProgressFn cb, void *ctx, ImageResult &out);
HRESULT VerifyImageOnDevice(const ImageSource &source, HANDLE image, ImageProgressFn cb, void *ctx, ImageResult &out);
/* Restore = ChangeKind::RestoreImage: ProposeChange validates (size, sector, protection, revision)
   and describes it; this executes after the broker's confirmation: lock + dismount, write, update,
   read back; a disk target comes back re-keyed. ExecuteChange(RestoreImage) calls it without progress. */
HRESULT RestoreImage(const ChangeRequest &request, ImageProgressFn cb, void *ctx, ImageResult &out, DiskIdentity *rekeyed);

/* ---- SYSTEM backend: attach and detach through the VirtDisk API when the machine has it ---- */

struct VdiskCapabilities
{
    Field<bool> Attach;         /* contract L"virtdisk.dll": absent on Orosi today (CONTRACTS 8, VD lane) */
};
VdiskCapabilities QueryVdiskCapabilities();
/* VHD, VHDX or ISO by extension; an ISO is always read-only; the disk stays attached after the
   call (permanent lifetime, as Disk Management's Attach VHD). physicalPath = \\.\PhysicalDriveN */
HRESULT AttachImage(const std::wstring &path, bool readOnly, std::wstring &physicalPath);
HRESULT DetachImage(const std::wstring &path);

} /* namespace orostor */
