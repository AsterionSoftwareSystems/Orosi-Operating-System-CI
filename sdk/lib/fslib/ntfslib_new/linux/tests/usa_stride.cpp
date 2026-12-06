/*
 * PROJECT:     LiberNT NTFS library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Update sequence stride: 512 bytes on every sector size, legacy read-only
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <cstdio>
#include <cstring>
#include <vector>

#include <ntfslib_new.h>
#include <ntfslib_new_internal.h>

static bool Failed;

static void
Check(bool Condition, const char* Message)
{
    if (!Condition)
    {
        std::fprintf(stderr, "usa_stride: %s\n", Message);
        Failed = true;
    }
}

/* A protected record of Size bytes whose USA covers every Stride bytes. */
static std::vector<UCHAR>
Protected(ULONG Size, ULONG Stride)
{
    std::vector<UCHAR> Buffer(Size, 0x5a);
    PNTFSRecordHeader Header = reinterpret_cast<PNTFSRecordHeader>(Buffer.data());
    PUSHORT Usa = reinterpret_cast<PUSHORT>(Buffer.data() + 0x30);
    ULONG Count = Size / Stride + 1;

    std::memcpy(Header->TypeID, "FILE", 4);
    Header->UpdateSequenceOffset = 0x30;
    Header->SizeOfUpdateSequence = (USHORT)Count;
    Usa[0] = 7;
    for (ULONG Index = 1; Index < Count; Index++)
    {
        PUSHORT Tail = reinterpret_cast<PUSHORT>(Buffer.data() + Index * Stride - 2);
        Usa[Index] = (USHORT)(0x1100 + Index);
        *Tail = 7;
    }
    return Buffer;
}

static PNTFSRecordHeader
HeaderOf(std::vector<UCHAR>& Buffer)
{
    return reinterpret_cast<PNTFSRecordHeader>(Buffer.data());
}

int
main()
{
    /* Windows 4Kn: 1024- and 4096-byte records with a 512-byte stride. */
    for (ULONG Size : {1024u, 4096u})
    {
        std::vector<UCHAR> R = Protected(Size, 512);
        Check(!NtfsIsLegacyFixup(HeaderOf(R), Size, 4096), "512 stride reported as legacy");
        Check(NT_SUCCESS(NtfsApplyFixup(HeaderOf(R), Size, 4096)), "512 stride refused on 4Kn");
        Check(*reinterpret_cast<PUSHORT>(R.data() + 510) == 0x1101, "512 stride tail not restored");
        Check(NT_SUCCESS(NtfsCommitFixup(HeaderOf(R), Size, 4096)), "512 stride commit refused");
        Check(*reinterpret_cast<PUSHORT>(R.data() + 510) == 8, "commit did not stamp at 512");
        Check(NT_SUCCESS(NtfsApplyFixup(HeaderOf(R), Size, 4096)), "commit/apply round trip");
    }

    /* Old ntfslib 4Kn layout: 4096-byte record, stride 4096. Read, never written. */
    {
        std::vector<UCHAR> R = Protected(4096, 4096);
        Check(NtfsIsLegacyFixup(HeaderOf(R), 4096, 4096), "legacy stride not detected");
        Check(NT_SUCCESS(NtfsApplyFixup(HeaderOf(R), 4096, 4096)), "legacy stride not readable");
        Check(*reinterpret_cast<PUSHORT>(R.data() + 4094) == 0x1101, "legacy tail not restored");
        Check(!NT_SUCCESS(NtfsCommitFixup(HeaderOf(R), 4096, 4096)), "legacy stride written");
    }

    /* On 512-byte sectors only the 512 stride exists; a torn sector is still caught. */
    {
        std::vector<UCHAR> R = Protected(4096, 4096);
        Check(!NtfsIsLegacyFixup(HeaderOf(R), 4096, 512), "legacy accepted on 512n");
        Check(!NT_SUCCESS(NtfsApplyFixup(HeaderOf(R), 4096, 512)), "wrong count accepted on 512n");
        std::vector<UCHAR> T = Protected(1024, 512);
        *reinterpret_cast<PUSHORT>(T.data() + 1022) = 9;
        Check(!NT_SUCCESS(NtfsApplyFixup(HeaderOf(T), 1024, 4096)), "torn sector accepted");
    }

    return Failed ? 1 : 0;
}
