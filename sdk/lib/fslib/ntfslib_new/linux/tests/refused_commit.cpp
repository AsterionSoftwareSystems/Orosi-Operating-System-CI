/*
 * PROJECT:     LiberNT NTFS library tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Refused commits during creates and deletes leave no stale or doubled index entries
 * COPYRIGHT:   Copyright 2026 Leeway Open Software <281492504+LeewayOpenSoftware@users.noreply.github.com>
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>

#include <ntfslib_new.h>
#include "ntfsformat.h"
#include "ntfs_linux.h"

#define HOST_STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001)
#define REFUSED ((NTSTATUS)0xC000009A)
#define DIRECTORIES 8
#define FILES 150

#ifndef O_BINARY
#define O_BINARY 0
#endif

static unsigned Seed;
static unsigned RefuseOneIn;
static unsigned Refused;

static bool
Refuse()
{
    if (!RefuseOneIn || rand_r(&Seed) % RefuseOneIn)
        return false;
    Refused++;
    return true;
}

/* What a disk holds that loses everything not committed; one block's commits can be refused for good. */
static int ShadowSource = -1;
static int ShadowTarget = -1;
static unsigned CommitCount;
static unsigned RefusedCommit;
static ULONGLONG RefusedOffset;

static NTSTATUS
ShadowCommit(ULONGLONG Offset, ULONGLONG Length)
{
    static char Buffer[65536];

    if (CommitCount++ == RefusedCommit)
        RefusedOffset = Offset;
    if (CommitCount > RefusedCommit && RefusedOffset >= Offset && RefusedOffset - Offset < Length)
        return REFUSED;
    while (Length)
    {
        size_t Part = Length < sizeof(Buffer) ? (size_t)Length : sizeof(Buffer);
        ssize_t Got = pread(ShadowSource, Buffer, Part, (off_t)Offset);

        if (Got <= 0)
            break;
        if (pwrite(ShadowTarget, Buffer, (size_t)Got, (off_t)Offset) != Got)
            return REFUSED;
        Offset += (ULONGLONG)Got;
        Length -= (ULONGLONG)Got;
    }
    return STATUS_SUCCESS;
}

/* The linker sends the library's commits here: the data is written, the commit may be refused. */
extern "C"
{
NTSTATUS __real_NtfsCommitRangeContext(void*, ULONGLONG, ULONG);
NTSTATUS __real_NtfsFlushVolumeContext(void*);

NTSTATUS
__wrap_NtfsCommitRangeContext(void* Context, ULONGLONG Offset, ULONG Length)
{
    if (ShadowTarget >= 0)
        return ShadowCommit(Offset, Length);
    return Refuse() ? REFUSED : __real_NtfsCommitRangeContext(Context, Offset, Length);
}

NTSTATUS
__wrap_NtfsFlushVolumeContext(void* Context)
{
    if (ShadowTarget >= 0)
        return ShadowCommit(0, ~0ULL);
    return Refuse() ? REFUSED : __real_NtfsFlushVolumeContext(Context);
}
}

namespace
{

struct HostContext
{
    int Descriptor;
};

NTSTATUS
HostWrite(void* Context, ULONGLONG Offset, ULONG Length, const void* Buffer)
{
    HostContext* Host = static_cast<HostContext*>(Context);
    const unsigned char* Bytes = static_cast<const unsigned char*>(Buffer);
    ULONG Done = 0;

    while (Done < Length)
    {
        ssize_t Written = pwrite(Host->Descriptor,
                                 Bytes + Done,
                                 Length - Done,
                                 static_cast<off_t>(Offset + Done));
        if (Written <= 0)
        {
            perror("pwrite");
            return HOST_STATUS_UNSUCCESSFUL;
        }
        Done += static_cast<ULONG>(Written);
    }
    return STATUS_SUCCESS;
}

void*
HostAllocate(void* Context, ULONG Length)
{
    (void)Context;
    return malloc(Length);
}

void
HostFree(void* Context, void* Buffer)
{
    (void)Context;
    free(Buffer);
}

BOOLEAN
HostProgress(void* Context, ULONG Percent)
{
    (void)Context;
    (void)Percent;
    return TRUE;
}

bool
Check(bool Condition, const char* Message)
{
    if (!Condition)
        std::fprintf(stderr, "refused_commit: %s\n", Message);
    return Condition;
}

bool
FormatImage(const char* Path, ULONGLONG Megabytes)
{
    const ULONG BytesPerSector = 512;
    const ULONGLONG SizeBytes = Megabytes * 1024 * 1024;
    HostContext Host;
    NtfsFormatParameters Parameters;
    WCHAR Label[] = { 'R', 'E', 'F', 0 };
    NTSTATUS Status;

    Host.Descriptor = open(Path, O_RDWR | O_CREAT | O_TRUNC | O_BINARY, 0644);
    if (Host.Descriptor < 0)
    {
        perror("open");
        return false;
    }
    if (ftruncate(Host.Descriptor, static_cast<off_t>(SizeBytes)) != 0)
    {
        perror("ftruncate");
        close(Host.Descriptor);
        return false;
    }

    std::memset(&Parameters, 0, sizeof(Parameters));
    Parameters.TotalSectors = SizeBytes / BytesPerSector;
    Parameters.BytesPerSector = BytesPerSector;
    Parameters.SectorsPerCluster = 8;
    Parameters.SectorsPerTrack = 63;
    Parameters.NumberOfHeads = 255;
    Parameters.MediaDescriptor = 0xF8;
    Parameters.CurrentTime = (static_cast<ULONGLONG>(time(nullptr)) + 11644473600ULL) * 10000000ULL;
    Parameters.VolumeLabel = Label;
    Parameters.QuickFormat = TRUE;
    Parameters.IoContext = &Host;
    Parameters.Write = HostWrite;
    Parameters.Allocate = HostAllocate;
    Parameters.Free = HostFree;
    Parameters.Progress = HostProgress;

    Status = NtfsVolumeFormat(&Parameters);
    fsync(Host.Descriptor);
    close(Host.Descriptor);
    return Check(NT_SUCCESS(Status), "NtfsVolumeFormat failed");
}

NTSTATUS
CreateName(PNtfsMasterFileTable Mft, const std::string& Name, bool IsDirectory, ULONG* Record = NULL)
{
    std::vector<WCHAR> Path(Name.begin(), Name.end());
    PNtfsFileRecord File = NULL;
    NTSTATUS Status;

    Path.push_back(0);
    Status = NtfsMasterFileTableCreateFile(Mft, Path.data(), static_cast<ULONG>(Name.size()),
                                           IsDirectory, 0, &File);
    if (File && Record)
        *Record = NtfsFileRecordGetNumber(File);
    if (File)
        NtfsFileRecordDestroy(File);
    return Status;
}

NTSTATUS
DeleteName(PNtfsMasterFileTable Mft, const std::string& Name)
{
    std::vector<WCHAR> Path(Name.begin(), Name.end());

    Path.push_back(0);
    return NtfsMasterFileTableDeleteFile(Mft, Path.data(), static_cast<ULONG>(Name.size()), FALSE);
}

std::string
FileName(int Directory, const char* Kind, int File)
{
    return "\\d" + std::to_string(Directory) + "\\" + Kind + std::to_string(File) + ".txt";
}

bool
Change(const char* Path)
{
    PNtfsVolume Volume = NULL;
    PNtfsMasterFileTable Mft;
    ULONG BytesPerSector = 0;
    bool Ok = false;

    if (!Check(NT_SUCCESS(NtfsDiskInitializeLinuxWritable(Path, &BytesPerSector)) &&
                   NT_SUCCESS(NtfsProbePartitionAndOpenVolume(BytesPerSector, &Volume)),
               "volume did not open"))
    {
        goto Out;
    }
    Mft = NtfsVolumeGetMft(Volume);
    for (int d = 0; d < DIRECTORIES; d++)
    {
        if (!Check(NT_SUCCESS(CreateName(Mft, "\\d" + std::to_string(d), true)), "directory not created"))
            goto Out;
        for (int f = 0; f < FILES; f++)
        {
            if (!Check(NT_SUCCESS(CreateName(Mft, FileName(d, "file-number-", f), false)), "file not created"))
                goto Out;
        }
    }

    /* A refused commit may leave a block allocated that nothing names; the check frees it. */
    NtfsSetShapeVerifyAfterMutation(FALSE);
    RefuseOneIn = 5;
    for (int d = 0; d < DIRECTORIES; d++)
    {
        for (int f = 0; f < FILES; f++)
        {
            if (f % 2 == 0)
                (void)CreateName(Mft, FileName(d, "another-new-file-", f), false);
            (void)DeleteName(Mft, FileName(d, "file-number-", f));
        }
    }
    RefuseOneIn = 0;
    std::printf("%u commits refused\n", Refused);
    Ok = Check(Refused != 0, "no commit was refused");

Out:
    if (Volume)
        NtfsVolumeDestroy(Volume);
    NtfsDiskCloseLinux();
    return Ok;
}

void
CountEvent(void* Context, NtfsCheckEvent Event, UINT64 Argument1, UINT64 Argument2)
{
    switch (Event)
    {
        case NtfsCheckIndexCorrupt:
        case NtfsCheckIndexBadEntry:
        case NtfsCheckIndexStaleEntry:
        case NtfsCheckNameNotIndexed:
        case NtfsCheckIndexDuplicateEntry:
        case NtfsCheckIndexTailTrimmed:
            std::fprintf(stderr, "event %d: 0x%llx 0x%llx\n", (int)Event,
                         (unsigned long long)Argument1, (unsigned long long)Argument2);
            ++*static_cast<unsigned*>(Context);
            break;
        default:
            break;
    }
}

bool
IndexesAreSound(const char* Path)
{
    PNtfsVolume Volume = NULL;
    NtfsCheckResult Result;
    ULONG BytesPerSector = 0;
    unsigned Damaged = 0;
    bool Ok;

    Ok = NT_SUCCESS(NtfsDiskInitializeLinux(Path, &BytesPerSector)) &&
         NT_SUCCESS(NtfsProbePartitionAndOpenVolume(BytesPerSector, &Volume)) &&
         NT_SUCCESS(NtfsVolumeCheck(Volume, FALSE, CountEvent, &Damaged, &Result));
    if (Volume)
        NtfsVolumeDestroy(Volume);
    NtfsDiskCloseLinux();
    return Check(Ok, "check failed") && Check(Damaged == 0, "stale, doubled or missing index entries");
}

bool
CopyImage(const std::string& From, const std::string& To)
{
    std::vector<char> Buffer(1 << 20);
    int Source = open(From.c_str(), O_RDONLY | O_BINARY);
    int Target = open(To.c_str(), O_RDWR | O_CREAT | O_TRUNC | O_BINARY, 0644);
    ssize_t Got = -1;

    while (Source >= 0 && Target >= 0 && (Got = read(Source, Buffer.data(), Buffer.size())) > 0)
    {
        if (write(Target, Buffer.data(), (size_t)Got) != Got)
        {
            Got = -1;
            break;
        }
    }
    if (Source >= 0)
        close(Source);
    if (Target >= 0)
        close(Target);
    return Got == 0;
}

struct LostNames
{
    ULONG Deleted;
    unsigned Count;
};

/* The deleted file may still have its record; every other name must be in the index. */
void
CountLostName(void* Context, NtfsCheckEvent Event, UINT64 Argument1, UINT64 Argument2)
{
    LostNames* Lost = static_cast<LostNames*>(Context);

    if (Event == NtfsCheckNameNotIndexed && Argument1 != Lost->Deleted && static_cast<int>(Argument2) > 0)
        Lost->Count++;
}

/* Deletes Name while one block never reaches the disk. No other name may leave the index on the disk. */
bool
DeleteWithLostBlock(const std::string& Base, const std::string& Name, ULONG Record, unsigned Refuse, bool* Hit)
{
    const std::string Image = Base + ".image", Shadow = Base + ".shadow";
    PNtfsVolume Volume = NULL;
    NtfsCheckResult Result;
    ULONG BytesPerSector = 0;
    LostNames Lost = { Record, 0 };
    bool Ok;

    if (!Check(CopyImage(Base, Image) && CopyImage(Base, Shadow), "image not copied"))
        return false;
    Ok = NT_SUCCESS(NtfsDiskInitializeLinuxWritable(Image.c_str(), &BytesPerSector)) &&
         NT_SUCCESS(NtfsProbePartitionAndOpenVolume(BytesPerSector, &Volume));
    CommitCount = 0;
    RefusedCommit = Refuse;
    ShadowSource = open(Image.c_str(), O_RDONLY | O_BINARY);
    ShadowTarget = open(Shadow.c_str(), O_RDWR | O_BINARY);
    Ok = Ok && ShadowSource >= 0 && ShadowTarget >= 0;
    if (Ok)
        (void)DeleteName(NtfsVolumeGetMft(Volume), Name);
    *Hit = CommitCount > Refuse;
    if (ShadowSource >= 0)
        close(ShadowSource);
    if (ShadowTarget >= 0)
        close(ShadowTarget);
    ShadowSource = ShadowTarget = -1;
    if (Volume)
        NtfsVolumeDestroy(Volume);
    NtfsDiskCloseLinux();
    if (!Check(Ok, "volume did not open"))
        return false;

    Volume = NULL;
    Ok = NT_SUCCESS(NtfsDiskInitializeLinux(Shadow.c_str(), &BytesPerSector)) &&
         NT_SUCCESS(NtfsProbePartitionAndOpenVolume(BytesPerSector, &Volume)) &&
         NT_SUCCESS(NtfsVolumeCheck(Volume, FALSE, CountLostName, &Lost, &Result));
    if (Volume)
        NtfsVolumeDestroy(Volume);
    NtfsDiskCloseLinux();
    if (Lost.Count)
        std::fprintf(stderr, "%s, commit %u refused: %u names not in the index on the disk\n", Name.c_str(), Refuse, Lost.Count);
    return Check(Ok, "check failed") && Lost.Count == 0;
}

std::string
Numbered(const char* Format, int Number)
{
    char Name[128];

    std::snprintf(Name, sizeof(Name), Format, Number);
    return std::string("\\d\\") + Name;
}

struct NamedFile
{
    std::string Name;
    ULONG Record;
};

/* Runs Change on the volume in Path. */
template <typename Callback>
bool
WithVolume(const std::string& Path, Callback Change)
{
    PNtfsVolume Volume = NULL;
    ULONG BytesPerSector = 0;
    bool Ok = NT_SUCCESS(NtfsDiskInitializeLinuxWritable(Path.c_str(), &BytesPerSector)) &&
              NT_SUCCESS(NtfsProbePartitionAndOpenVolume(BytesPerSector, &Volume)) &&
              Change(NtfsVolumeGetMft(Volume));

    if (Volume)
        NtfsVolumeDestroy(Volume);
    NtfsDiskCloseLinux();
    return Ok;
}

/* Fills \d for one shape and gives the files to delete, in order. */
bool
MakeShape(PNtfsMasterFileTable Mft, int Shape, std::vector<NamedFile>* Victims)
{
    const char* LongFormat = "a-rather-long-name-to-fill-the-index-blocks-soon-%04d";
    const int Names = 100;
    std::vector<NamedFile> Files;
    bool Ok = NT_SUCCESS(CreateName(Mft, "\\d", true));

    if (Shape < 3)
    {
        for (int f = 0; Ok && f < Names; f++)
        {
            Files.push_back({ Numbered(LongFormat, f), 0 });
            Ok = NT_SUCCESS(CreateName(Mft, Files[f].Name, false, &Files[f].Record));
        }
        for (int Index = 0; Ok && Index < 45; Index++)
            Victims->push_back(Files[Shape == 0 ? Index : Shape == 1 ? (Names / 2 + Index) % Names : Names - 1 - Index]);
        return Ok;
    }

    /* Short names left of a block of long ones: that block has no key that fits the root. */
    for (int f = 0; Ok && f < 46; f++)
    {
        Files.push_back({ Numbered("k-%02d", f), 0 });
        Ok = NT_SUCCESS(CreateName(Mft, Files[f].Name, false, &Files[f].Record));
    }
    for (int f = 0; Ok && f < 19; f++)
    {
        Ok = NT_SUCCESS(CreateName(Mft, Numbered("k-x%02d-", f) + std::string(57, '0'), false));
        for (int Short = 0; Ok && Short < 3 && Files.size() > 18; Short++)
        {
            Ok = NT_SUCCESS(DeleteName(Mft, Files.back().Name));
            Files.pop_back();
        }
    }
    *Victims = Files;
    return Ok;
}

bool
LostBlocks(const std::string& Base)
{
    unsigned Tries = 0, Bad = 0;

    for (int Shape = 0; Shape < 4; Shape++)
    {
        std::vector<NamedFile> Victims;

        if (!Check(FormatImage(Base.c_str(), 16) &&
                       WithVolume(Base, [&](PNtfsMasterFileTable Mft) { return MakeShape(Mft, Shape, &Victims); }),
                   "names not created"))
        {
            return false;
        }
        for (const NamedFile& File : Victims)
        {
            bool Hit = true;

            for (unsigned Refuse = 0; Hit && Refuse < 64; Refuse++, Tries++)
                Bad += !DeleteWithLostBlock(Base, File.Name, File.Record, Refuse, &Hit);
            if (!Check(WithVolume(Base, [&](PNtfsMasterFileTable Mft) { return NT_SUCCESS(DeleteName(Mft, File.Name)); }),
                       "name not deleted"))
            {
                return false;
            }
        }
    }
    std::printf("%u deletes with a block that never reached the disk, %u lost names\n", Tries, Bad);
    return Check(Tries > 100, "too few commits") && Check(Bad == 0, "a name left the index on the disk");
}

} /* namespace */

int
main()
{
    const char* TempRoot = std::getenv("TMPDIR");
    std::string Template = std::string(TempRoot && *TempRoot ? TempRoot : "/tmp") +
                           "/ntfslib-refused-commit-XXXXXX";
    std::vector<char> PathBuffer(Template.begin(), Template.end());
    bool Ok = true;
    int Fd;

    PathBuffer.push_back(0);
    Fd = mkstemp(PathBuffer.data());
    if (Fd < 0)
    {
        perror("mkstemp");
        return 1;
    }
    close(Fd);

    for (unsigned Round = 1; Ok && Round <= 6; Round++)
    {
        Seed = Round;
        Refused = 0;
        Ok = FormatImage(PathBuffer.data(), 64) && Change(PathBuffer.data()) && IndexesAreSound(PathBuffer.data());
    }
    Ok = Ok && LostBlocks(PathBuffer.data());
    unlink(PathBuffer.data());
    unlink((std::string(PathBuffer.data()) + ".image").c_str());
    unlink((std::string(PathBuffer.data()) + ".shadow").c_str());
    if (Ok)
        std::printf("refused_commit: passed\n");
    return Ok ? 0 : 1;
}
