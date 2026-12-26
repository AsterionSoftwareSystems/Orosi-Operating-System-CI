/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Diagnostic: concurrent cluster allocation on FAT volumes, kept for an offline chain check
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

#define STRESS_THREADS 4

typedef struct _STRESS
{
    WCHAR Dir[MAX_PATH];
    ULONG Index;
    DWORD Until;
    ULONG Files;
    ULONG Failures;
    DWORD FirstError;
} STRESS, *PSTRESS;

/* Grows files one cluster-sized write at a time; every append allocates and links a new cluster */
static DWORD WINAPI StressThread(PVOID Parameter)
{
    static UCHAR Pattern[STRESS_THREADS][4096];
    PSTRESS Stress = Parameter;
    UCHAR *Data = Pattern[Stress->Index];
    WCHAR Path[MAX_PATH];
    ULONG n, k;

    memset(Data, 0x41 + Stress->Index, sizeof(Pattern[0]));
    for (n = 0; GetTickCount() < Stress->Until && n < 2000; n++)
    {
        HANDLE File;
        BOOL NoBuffering = ((n % 4) == 3);
        ULONG Chunks = 4 + (n * 7 + Stress->Index * 3) % 60;

        StringCchPrintfW(Path, ARRAYSIZE(Path), L"%ls\\t%lu_%04lu.bin", Stress->Dir, Stress->Index, n);
        File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           NoBuffering ? FILE_FLAG_NO_BUFFERING : 0, NULL);
        if (File == INVALID_HANDLE_VALUE)
        {
            if (Stress->Failures++ == 0)
                Stress->FirstError = GetLastError();
            continue;
        }
        for (k = 0; k < Chunks; k++)
        {
            DWORD Written;

            if (!WriteFile(File, Data, NoBuffering ? 4096 : 1024, &Written, NULL))
            {
                if (Stress->Failures++ == 0)
                    Stress->FirstError = GetLastError() | (NoBuffering ? 0x80000000 : 0);
                break;
            }
        }
        CloseHandle(File);
        Stress->Files++;
    }
    return 0;
}

/* Deletes what an earlier run left, so every run allocates the same way and frees clusters first */
static void DeleteEarlierRun(PCWSTR Dir)
{
    WCHAR Pattern[MAX_PATH], Path[MAX_PATH];
    WIN32_FIND_DATAW Data;
    HANDLE Find;
    ULONG i;

    for (i = 0; i < STRESS_THREADS; i++)
    {
        StringCchPrintfW(Pattern, ARRAYSIZE(Pattern), L"%ls\\d%lu\\*.bin", Dir, i);
        Find = FindFirstFileW(Pattern, &Data);
        if (Find != INVALID_HANDLE_VALUE)
        {
            do
            {
                StringCchPrintfW(Path, ARRAYSIZE(Path), L"%ls\\d%lu\\%ls", Dir, i, Data.cFileName);
                DeleteFileW(Path);
            } while (FindNextFileW(Find, &Data));
            FindClose(Find);
        }
    }
}

static void StressVolume(PCWSTR Volume, ULONG Seconds)
{
    STRESS Stress[STRESS_THREADS];
    HANDLE Thread[STRESS_THREADS];
    WCHAR Dir[MAX_PATH];
    ULONG i, Files = 0, Failures = 0;
    DWORD Until = GetTickCount() + Seconds * 1000;

    StringCchPrintfW(Dir, ARRAYSIZE(Dir), L"%lsfatstress", Volume);
    DeleteEarlierRun(Dir);
    CreateDirectoryW(Dir, NULL);
    for (i = 0; i < STRESS_THREADS; i++)
    {
        StringCchPrintfW(Stress[i].Dir, ARRAYSIZE(Stress[i].Dir), L"%ls\\d%lu", Dir, i);
        CreateDirectoryW(Stress[i].Dir, NULL);
        Stress[i].Index = i;
        Stress[i].Until = Until;
        Stress[i].Files = 0;
        Stress[i].Failures = 0;
        Stress[i].FirstError = 0;
        Thread[i] = CreateThread(NULL, 0, StressThread, &Stress[i], 0, NULL);
    }
    WaitForMultipleObjects(STRESS_THREADS, Thread, TRUE, INFINITE);
    for (i = 0; i < STRESS_THREADS; i++)
    {
        CloseHandle(Thread[i]);
        Files += Stress[i].Files;
        Failures += Stress[i].Failures;
        if (Stress[i].Failures != 0)
            trace("thread %lu: %lu failures, first error 0x%lx\n", i, Stress[i].Failures, Stress[i].FirstError);
    }
    trace("%ls: %lu files, %lu failures\n", Volume, Files, Failures);
    ok(Files != 0, "%ls: no file written\n", Volume);
}

START_TEST(FatAllocStress)
{
    WCHAR Volume[MAX_PATH], FsName[32];
    HANDLE Find;
    ULONG Volumes = 0;

    Find = FindFirstVolumeW(Volume, ARRAYSIZE(Volume));
    if (Find == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if (GetVolumeInformationW(Volume, NULL, 0, NULL, NULL, NULL, FsName, ARRAYSIZE(FsName)) && !_wcsicmp(FsName, L"FAT32"))
        {
            trace("FAT32 volume %ls\n", Volume);
            StressVolume(Volume, 60);
            Volumes++;
        }
    } while (FindNextVolumeW(Find, Volume, ARRAYSIZE(Volume)));
    FindVolumeClose(Find);
    ok(Volumes != 0, "no FAT32 volume\n");
}
