/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests that QueryInterruptTimePrecise moves between clock ticks
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#include "precomp.h"

#define PRECISE_ATTEMPTS 16

typedef VOID (WINAPI *PFN_QUERY_INTERRUPT_TIME)(PULONGLONG);

static VOID
SpinFor100ns(_In_ ULONGLONG Duration, _In_ LONGLONG Frequency)
{
    LARGE_INTEGER Start, Now;

    QueryPerformanceCounter(&Start);
    do
    {
        QueryPerformanceCounter(&Now);
    } while ((ULONGLONG)(Now.QuadPart - Start.QuadPart) * 10000000ULL / (ULONGLONG)Frequency < Duration);
}

typedef struct _CLOCK_READER
{
    PFN_QUERY_INTERRUPT_TIME QueryPrecise;
    VOID (WINAPI *QuerySystem)(LPFILETIME);
    DWORD Processor, End;
    ULONGLONG Count, Wrong, Value;
} CLOCK_READER;

/* A reading an hour away from the first one is wrong */
static BOOL
IsFarAway(_In_ ULONGLONG Time, _In_ ULONGLONG First)
{
    return Time + 36000000000ULL < First || Time > First + 36000000000ULL;
}

static DWORD WINAPI
ClockReaderThread(_In_ PVOID Parameter)
{
    CLOCK_READER *Reader = Parameter;
    ULARGE_INTEGER FirstSystem, System;
    ULONGLONG First, Time;
    FILETIME FileTime;
    ULONG i;

    SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)1 << Reader->Processor);
    GetSystemTimeAsFileTime(&FileTime);
    FirstSystem.LowPart = FileTime.dwLowDateTime;
    FirstSystem.HighPart = FileTime.dwHighDateTime;
    First = GetTickCount64() * 10000;

    while ((LONG)(Reader->End - GetTickCount()) > 0)
    {
        for (i = 0; i < 1000; i++, Reader->Count++)
        {
            Reader->QueryPrecise(&Time);
            if (IsFarAway(Time, First))
            {
                Reader->Wrong++;
                Reader->Value = Time;
            }
            Reader->QuerySystem(&FileTime);
            System.LowPart = FileTime.dwLowDateTime;
            System.HighPart = FileTime.dwHighDateTime;
            if (IsFarAway(System.QuadPart, FirstSystem.QuadPart))
            {
                Reader->Wrong++;
                Reader->Value = System.QuadPart;
            }
        }
    }
    return 0;
}

/* The clock ticks on one processor while all of them read it */
static VOID
TestAllProcessors(_In_ PFN_QUERY_INTERRUPT_TIME QueryPrecise)
{
    CLOCK_READER Readers[8] = {{0}};
    HANDLE Threads[8];
    SYSTEM_INFO Info;
    DWORD i, Count, End = GetTickCount() + 3000;

    GetSystemInfo(&Info);
    Count = min(Info.dwNumberOfProcessors, 8);
    for (i = 0; i < Count; i++)
    {
        Readers[i].QueryPrecise = QueryPrecise;
        Readers[i].QuerySystem = (PVOID)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetSystemTimePreciseAsFileTime");
        Readers[i].Processor = i;
        Readers[i].End = End;
        Threads[i] = Readers[i].QuerySystem ? CreateThread(NULL, 0, ClockReaderThread, &Readers[i], 0, NULL) : NULL;
        ok(Threads[i] != NULL, "No thread for processor %lu\n", i);
    }
    for (i = 0; i < Count; i++)
    {
        if (!Threads[i]) continue;
        WaitForSingleObject(Threads[i], INFINITE);
        CloseHandle(Threads[i]);
        ok(Readers[i].Count != 0, "Processor %lu did not read the clocks\n", i);
        ok(Readers[i].Wrong == 0, "Processor %lu: %I64u of %I64u readings are wrong, for example %I64x\n",
           i, Readers[i].Wrong, Readers[i].Count, Readers[i].Value);
    }
}

START_TEST(QueryInterruptTimePrecise)
{
    PFN_QUERY_INTERRUPT_TIME QueryTick, QueryPrecise;
    ULONGLONG Tick1, Tick2, Precise1, Precise2, Spin;
    DWORD Adjustment, Increment;
    BOOL AdjustmentDisabled;
    LARGE_INTEGER Frequency;
    ULONG Attempt;
    BOOL Checked = FALSE;
    /* Windows 11 exports both from kernelbase only */
    HMODULE KernelBase = GetModuleHandleW(L"kernelbase.dll");

    QueryTick = (PFN_QUERY_INTERRUPT_TIME)GetProcAddress(KernelBase, "QueryInterruptTime");
    QueryPrecise = (PFN_QUERY_INTERRUPT_TIME)GetProcAddress(KernelBase, "QueryInterruptTimePrecise");
    if (!QueryTick || !QueryPrecise)
    {
        skip("QueryInterruptTime or QueryInterruptTimePrecise is not exported\n");
        return;
    }

    ok(QueryPerformanceFrequency(&Frequency), "QueryPerformanceFrequency failed\n");
    ok(GetSystemTimeAdjustment(&Adjustment, &Increment, &AdjustmentDisabled), "GetSystemTimeAdjustment failed: %lu\n", GetLastError());
    if (Frequency.QuadPart == 0 || Increment == 0)
        return;

    /* A quarter of a tick fits between two ticks most of the time */
    Spin = Increment / 4;

    for (Attempt = 0; Attempt < PRECISE_ATTEMPTS && !Checked; Attempt++)
    {
        QueryTick(&Tick1);
        QueryPrecise(&Precise1);
        SpinFor100ns(Spin, Frequency.QuadPart);
        QueryPrecise(&Precise2);
        QueryTick(&Tick2);

        ok(Precise1 >= Tick1, "The precise interrupt time %I64u is behind the tick time %I64u\n", Precise1, Tick1);
        if (Tick1 != Tick2)
            continue;

        Checked = TRUE;
        ok(Precise2 - Precise1 >= Spin * 3 / 4,
           "The precise interrupt time moved %I64u within one tick after %I64u had passed\n", Precise2 - Precise1, Spin);
    }

    ok(Checked, "No two readings fell within one clock tick in %u attempts\n", PRECISE_ATTEMPTS);
    TestAllProcessors(QueryPrecise);
}
