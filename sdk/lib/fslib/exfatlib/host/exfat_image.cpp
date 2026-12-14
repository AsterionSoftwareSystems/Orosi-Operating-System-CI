/*
 * PROJECT:     Orosi exFAT File System Management
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Host tool: format a file-backed image as exFAT, check it, or make a zero image
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "hostenv.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cctype>

namespace
{

int Usage()
{
    fprintf(stderr,
            "exfat_image format <image> <MiB> <sector-size> <label> <cluster-KiB|0> [--full]\n"
            "exfat_image check  <image> <sector-size> [<expected-label> [<expected-cluster-bytes>]]\n"
            "exfat_image zeros  <image> <MiB>\n");
    return 2;
}

void Report(void *, const char *Text)
{
    printf("  %s\n", Text);
}

void Progress(void *Last, unsigned Percent)
{
    unsigned *Shown = static_cast<unsigned *>(Last);
    if (Percent / 25 > *Shown / 25 || Percent == 100)
    {
        *Shown = Percent;
        printf("  %u%%\n", Percent);
    }
}

/* Command-line label to UTF-16: UTF-8, "%XXXX" for one UTF-16 unit in hex (so a
 * test names non-ASCII labels in pure ASCII whatever the host console does), and
 * "-" for no label (CMake drops an empty argument). */
unsigned Utf16Label(const char *Text, unsigned short *Out, unsigned Max)
{
    if (strcmp(Text, "-") == 0)
        return 0;
    unsigned n = 0;
    const unsigned char *p = reinterpret_cast<const unsigned char *>(Text);
    while (*p)
    {
        unsigned cp;
        if (*p == '%' && isxdigit(p[1]) && isxdigit(p[2]) && isxdigit(p[3]) && isxdigit(p[4]))
        {
            char Hex[5] = { static_cast<char>(p[1]), static_cast<char>(p[2]), static_cast<char>(p[3]), static_cast<char>(p[4]), 0 };
            cp = static_cast<unsigned>(strtoul(Hex, nullptr, 16));
            p += 5;
        }
        else if (*p < 0x80)
        {
            cp = *p++;
        }
        else if ((*p & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80)
        {
            cp = ((p[0] & 0x1F) << 6) | (p[1] & 0x3F);
            p += 2;
        }
        else if ((*p & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80)
        {
            cp = ((p[0] & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F);
            p += 3;
        }
        else
        {
            return ~0u; /* not UTF-8, or outside the BMP */
        }
        if (n == Max)
            return ~0u;
        Out[n++] = static_cast<unsigned short>(cp);
    }
    return n;
}

int Format(int argc, char **argv)
{
    if (argc < 7)
        return Usage();
    const char *Path = argv[2];
    unsigned long long Mib = strtoull(argv[3], nullptr, 10);
    unsigned Sector = static_cast<unsigned>(strtoul(argv[4], nullptr, 10));
    const char *LabelText = argv[5];
    unsigned ClusterKib = static_cast<unsigned>(strtoul(argv[6], nullptr, 10));
    bool Full = argc > 7 && strcmp(argv[7], "--full") == 0;

    unsigned short Label[16];
    unsigned LabelLength = Utf16Label(LabelText, Label, 16);
    if (LabelLength == ~0u)
    {
        fprintf(stderr, "label is not valid UTF-8 or is too long\n");
        return 1;
    }

    HostImage Image;
    if (!Image.Open(Path, Sector, Mib * 1024 * 1024, true))
    {
        fprintf(stderr, "cannot create %s\n", Path);
        return 1;
    }
    EXFAT_FORMAT_OPTIONS Options = {};
    Options.ClusterBytes = ClusterKib * 1024;
    Options.Label = Label;
    Options.LabelLength = LabelLength;
    Options.ZeroFill = Full;
    unsigned Shown = 0;
    printf("format %s: %llu MiB, %u-byte sectors, label \"%s\", cluster %s%s\n", Path, Mib, Sector,
           LabelText, ClusterKib ? argv[6] : "default", Full ? ", full" : "");
    EXFAT_RESULT Result = ExfatCoreFormat(&Image.Device, &HostEnv, &Options, Progress, Report, &Shown);
    Image.Close();
    if (Result != EXFAT_OK)
    {
        fprintf(stderr, "format failed: %s\n", ExfatResultText(Result));
        return 1;
    }
    return 0;
}

int Check(int argc, char **argv)
{
    if (argc < 4)
        return Usage();
    const char *Path = argv[2];
    unsigned Sector = static_cast<unsigned>(strtoul(argv[3], nullptr, 10));
    const char *ExpectLabel = argc > 4 ? argv[4] : nullptr;
    unsigned ExpectCluster = argc > 5 ? static_cast<unsigned>(strtoul(argv[5], nullptr, 10)) : 0;

    HostImage Image;
    if (!Image.Open(Path, Sector, 0, false))
    {
        fprintf(stderr, "cannot open %s\n", Path);
        return 1;
    }
    EXFAT_CHECK_INFO Info;
    EXFAT_RESULT Result = ExfatCoreCheck(&Image.Device, &HostEnv, &Info, Report, nullptr);
    Image.Close();
    if (Result != EXFAT_OK)
    {
        fprintf(stderr, "check failed: %s\n", ExfatResultText(Result));
        return 1;
    }
    char Label[64] = {};
    unsigned n = 0;
    for (unsigned i = 0; i < Info.LabelLength; i++)
    {
        unsigned cp = Info.Label[i];
        if (cp < 0x80)
            Label[n++] = static_cast<char>(cp);
        else if (cp < 0x800)
        {
            Label[n++] = static_cast<char>(0xC0 | (cp >> 6));
            Label[n++] = static_cast<char>(0x80 | (cp & 0x3F));
        }
        else
        {
            Label[n++] = static_cast<char>(0xE0 | (cp >> 12));
            Label[n++] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            Label[n++] = static_cast<char>(0x80 | (cp & 0x3F));
        }
    }
    printf("check %s: exFAT, label \"%s\", serial %04lX-%04lX, cluster %u bytes, %llu clusters, %llu free, %u root entries\n",
           Path, Label, Info.VolumeSerial >> 16, Info.VolumeSerial & 0xFFFF, Info.ClusterBytes, Info.TotalClusters,
           Info.FreeClusters, Info.RootEntries);
    int Failures = 0;
    if (ExpectLabel)
    {
        unsigned short Expect[16];
        unsigned ExpectLength = Utf16Label(ExpectLabel, Expect, 16);
        bool Same = ExpectLength == Info.LabelLength;
        for (unsigned i = 0; Same && i < ExpectLength; i++)
            Same = Expect[i] == Info.Label[i];
        if (!Same)
        {
            fprintf(stderr, "label mismatch: expected \"%s\"\n", ExpectLabel);
            Failures++;
        }
    }
    if (ExpectCluster && ExpectCluster != Info.ClusterBytes)
    {
        fprintf(stderr, "cluster size mismatch: expected %u\n", ExpectCluster);
        Failures++;
    }
    if (Info.RootEntries != 0)
    {
        fprintf(stderr, "a fresh volume must have an empty root directory\n");
        Failures++;
    }
    if (Info.FreeClusters == 0 || Info.FreeClusters > Info.TotalClusters)
    {
        fprintf(stderr, "free cluster count out of range\n");
        Failures++;
    }
    return Failures ? 1 : 0;
}

int Zeros(int argc, char **argv)
{
    if (argc < 4)
        return Usage();
    HostImage Image;
    unsigned long long Mib = strtoull(argv[3], nullptr, 10);
    if (!Image.Open(argv[2], 512, Mib * 1024 * 1024, true))
    {
        fprintf(stderr, "cannot create %s\n", argv[2]);
        return 1;
    }
    Image.Close();
    return 0;
}

} // namespace

int main(int argc, char **argv)
{
    if (argc < 2)
        return Usage();
    if (strcmp(argv[1], "format") == 0)
        return Format(argc, argv);
    if (strcmp(argv[1], "check") == 0)
        return Check(argc, argv);
    if (strcmp(argv[1], "zeros") == 0)
        return Zeros(argc, argv);
    return Usage();
}
