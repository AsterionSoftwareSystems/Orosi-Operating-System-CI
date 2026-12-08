// Orosi: Disk Management operations without UI, shared by the window and the VM readback tests. Language: C++.
#pragma once
#include "console.hpp"
#include <vector>
namespace orosi {
struct DiskPartition {DWORD number; ULONGLONG offset, length; BYTE type; bool boot;};
struct DiskLayout {bool initialized; DWORD signature; ULONGLONG size; std::vector<DiskPartition> partitions; bool complex;};
DiskLayout readDisk(DWORD disk);
void initializeDisk(DWORD disk);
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
}
