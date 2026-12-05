/*
 * PROJECT:     LiberNT NTFS library tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Validate Windows Server 2025 4Kn structures (A4 dumps) against
 *              the fixed 512-byte update-sequence stride
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware <281492504+LeewayOpenSoftware@users.noreply.github.com>
 */

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <ntfslib_new.h>
#include <ntfslib_new_internal.h>

namespace
{

unsigned char*
LoadFile(const char* Path, size_t* SizeOut)
{
    FILE* Stream = fopen(Path, "rb");
    if (!Stream)
    {
        fprintf(stderr, "%s: %s\n", Path, strerror(errno));
        return nullptr;
    }

    fseek(Stream, 0, SEEK_END);
    long Size = ftell(Stream);
    fseek(Stream, 0, SEEK_SET);

    unsigned char* Buffer = static_cast<unsigned char*>(malloc(Size));
    if (!Buffer || fread(Buffer, 1, Size, Stream) != static_cast<size_t>(Size))
    {
        fprintf(stderr, "%s: read failed\n", Path);
        free(Buffer);
        fclose(Stream);
        return nullptr;
    }

    fclose(Stream);
    *SizeOut = static_cast<size_t>(Size);
    return Buffer;
}

int
CheckStructure(const unsigned char* Structure,
               ULONG Size,
               const char* What,
               ULONG Index)
{
    PNTFSRecordHeader Header =
        reinterpret_cast<PNTFSRecordHeader>(const_cast<unsigned char*>(Structure));
    ULONG Expected = Size / NTFS_USA_STRIDE + 1;
    if (Header->SizeOfUpdateSequence != Expected)
    {
        fprintf(stderr,
                "%s %lu: USA count %u, expected %lu (stride %u)\n",
                What,
                static_cast<unsigned long>(Index),
                Header->SizeOfUpdateSequence,
                static_cast<unsigned long>(Expected),
                NTFS_USA_STRIDE);
        return -1;
    }

    unsigned char* Copy = static_cast<unsigned char*>(malloc(Size));
    memcpy(Copy, Structure, Size);
    NTSTATUS Status = NtfsApplyFixup(
        reinterpret_cast<PNTFSRecordHeader>(Copy), Size, 4096);
    free(Copy);
    if (!NT_SUCCESS(Status))
    {
        fprintf(stderr,
                "%s %lu: NtfsApplyFixup rejected a Windows Server 2025 4Kn structure: 0x%08lx\n",
                What,
                static_cast<unsigned long>(Index),
                static_cast<unsigned long>(Status));
        return -1;
    }

    return 1;
}

unsigned char*
LoadFirstRecord(const char* Dir)
{
    char Path[1024];
    snprintf(Path, sizeof(Path), "%s/mft_first128.bin", Dir);
    size_t Size;
    unsigned char* Mft = LoadFile(Path, &Size);
    if (!Mft)
        return nullptr;
    if (Size < 1024)
    {
        free(Mft);
        return nullptr;
    }
    unsigned char* Record = static_cast<unsigned char*>(malloc(1024));
    memcpy(Record, Mft, 1024);
    free(Mft);
    return Record;
}

}

int
main(int Argc, char** Argv)
{
    if (Argc != 2)
    {
        fprintf(stderr, "usage: %s <fixture dir>\n", Argv[0]);
        return 2;
    }

    char Path[1024];
    size_t Size;
    int Records = 0;

    snprintf(Path, sizeof(Path), "%s/mft_first128.bin", Argv[1]);
    unsigned char* Mft = LoadFile(Path, &Size);
    if (!Mft)
        return 1;
    if (Size % 1024 != 0)
    {
        fprintf(stderr, "mft_first128.bin: size %zu is not a record multiple\n", Size);
        return 1;
    }

    for (size_t Off = 0; Off < Size; Off += 1024)
    {
        if (memcmp(Mft + Off, "FILE", 4) != 0)
            continue;
        int R = CheckStructure(Mft + Off, 1024, "FILE record",
                               static_cast<ULONG>(Off / 1024));
        if (R < 0)
            return 1;
        Records += R;
    }
    free(Mft);

    if (Records < 12)
    {
        fprintf(stderr,
                "only %d FILE records validated; the fixture must carry the metadata set\n",
                Records);
        return 1;
    }

    snprintf(Path, sizeof(Path), "%s/logfile_first64k.bin", Argv[1]);
    unsigned char* Log = LoadFile(Path, &Size);
    if (!Log)
        return 1;

    int Pages = 0;
    for (size_t Off = 0; Off + 4096 <= Size && Pages < 2; Off += 4096)
    {
        if (memcmp(Log + Off, "RSTR", 4) != 0)
            continue;
        int R = CheckStructure(Log + Off, 4096, "RSTR page",
                               static_cast<ULONG>(Off / 4096));
        if (R < 0)
            return 1;
        Pages += R;
    }
    free(Log);

    if (Pages != 2)
    {
        fprintf(stderr, "expected both restart pages, validated %d\n", Pages);
        return 1;
    }

    unsigned char* Bad = LoadFirstRecord(Argv[1]);
    if (!Bad)
        return 1;
    Bad[NTFS_USA_STRIDE - sizeof(USHORT)] ^= 0xFF;
    if (NT_SUCCESS(NtfsApplyFixup(reinterpret_cast<PNTFSRecordHeader>(Bad), 1024, 4096)))
    {
        fprintf(stderr, "a torn trailer was accepted\n");
        return 1;
    }
    free(Bad);

    Bad = LoadFirstRecord(Argv[1]);
    if (!Bad)
        return 1;
    reinterpret_cast<PNTFSRecordHeader>(Bad)->SizeOfUpdateSequence = 2;
    if (NT_SUCCESS(NtfsApplyFixup(reinterpret_cast<PNTFSRecordHeader>(Bad), 1024, 4096)))
    {
        fprintf(stderr,
                "a sector-strided USA count (the pre-fix 4Kn shape) was accepted\n");
        return 1;
    }
    free(Bad);

    printf("usa_stride_a4: %d FILE records and %d RSTR pages validated\n",
           Records, Pages);
    return 0;
}
