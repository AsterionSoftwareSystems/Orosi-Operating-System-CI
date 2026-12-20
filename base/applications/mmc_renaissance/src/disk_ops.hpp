// Orosi: Disk Management operations without UI, shared by the window and the VM readback tests. Language: C++.
#pragma once
#include "console.hpp"
#include <vector>
namespace orosi {
struct DiskPartition {DWORD number; ULONGLONG offset, length; BYTE type; bool boot; GUID gptType{}; GUID gptId{}; Text name{}; ULONGLONG attributes=0; bool logical=false, container=false; ULONGLONG ebr=0; /* logical drive: where its extended boot record is */};
// gpt: GUID partition table; complex: an MBR layout with an extended partition (its logical drives are listed with logical=true)
struct DiskLayout {bool initialized; DWORD signature; ULONGLONG size; std::vector<DiskPartition> partitions; bool complex; bool gpt=false; GUID diskId{}; ULONGLONG firstUsable=0, lastUsable=0;};
DiskLayout readDisk(DWORD disk);
void initializeDisk(DWORD disk, bool gpt=false);
DWORD createPartition(DWORD disk, ULONGLONG offset, ULONGLONG length, BYTE type);
void deletePartition(DWORD disk, ULONGLONG offset);
bool volumeExtent(const Text& volume, DWORD& disk, ULONGLONG& offset);
bool protectedVolume(const Text& volume);
void requireUnprotected(const Text& volume);
Text partitionVolume(DWORD disk, ULONGLONG offset, DWORD timeoutMs);
std::vector<wchar_t> driveLetters(const Text& volume);
void assignDriveLetter(const Text& volume, wchar_t letter);
void removeDriveLetter(wchar_t letter);
void formatVolumeRoot(const Text& rootPath, const Text& fileSystem, const Text& label, bool quick);
void formatVolume(wchar_t letter, const Text& fileSystem, const Text& label, bool quick);
// Disk Management (Windows 11): volumes on MBR (primary, then logical drives in an extended partition, as Windows
// does after three primaries) and GPT disks (basic data, with the 16 MB reserved partition created first).
struct FreeRegion {ULONGLONG offset, length; bool inExtended;};
std::vector<FreeRegion> freeRegions(const DiskLayout& layout);
DWORD createVolumePartition(DWORD disk, ULONGLONG offset, ULONGLONG length, BYTE mbrType); // returns the partition number
void deleteVolumePartition(DWORD disk, ULONGLONG offset);
void markActive(DWORD disk, ULONGLONG offset);
void convertDisk(DWORD disk, bool gpt);            // empty disks only, as Windows
void setDiskOnline(DWORD disk, bool online);
// the disk holds the Windows, boot or page file volume, the active partition or an EFI System Partition
bool systemDisk(DWORD disk);
ULONGLONG maxExtend(DWORD disk, ULONGLONG offset);  // contiguous unallocated bytes after the partition
void extendVolume(const Text& volume, ULONGLONG bytes);
ULONGLONG shrinkableBytes(const Text& volume);      // beyond the last allocated cluster
void shrinkVolume(const Text& volume, ULONGLONG bytes);
const wchar_t* partitionKind(const DiskLayout& layout, const DiskPartition& p); // "Primary Partition", "Basic Data Partition", ...
// disk_props.cpp: Disk properties read back from IOCTLs and the volume APIs.
struct DiskVolumeInfo {DWORD partition=0; ULONGLONG offset=0, length=0; BYTE type=0; bool boot=false; Text volume, label, fileSystem; std::vector<wchar_t> letters; bool hasFileSystem=false; ULONGLONG total=0, free=0;};
struct DiskProperties {DWORD number=0; DiskLayout layout{}; Text model, bus; bool removable=false; DWORD bytesPerSector=0; ULONGLONG sectors=0; std::vector<DiskVolumeInfo> volumes;};
DiskProperties diskProperties(DWORD disk);
std::vector<std::pair<Text,Text>> diskPropertyRows(const DiskProperties& p);
std::vector<std::pair<Text,Text>> diskVolumeRows(const DiskProperties& p);
void showDiskProperties(HWND owner, DWORD disk);
int showDiskManagement(Target); // diskmgr_window.cpp: diskmgmt.msc, the Windows 11 window
}
