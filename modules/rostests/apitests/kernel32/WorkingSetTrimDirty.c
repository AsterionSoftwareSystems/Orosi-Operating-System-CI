/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Writes to a mapped file survive working set trimming
 */

#include "precomp.h"

#define TRIM_PAGES 64
#define TRIM_WRITERS 2
#define TRIM_MILLISECONDS 3000

static PUCHAR View;
static SIZE_T PageSize;
static volatile LONG Stop;
static volatile ULONG LastValue[TRIM_PAGES];

static DWORD WINAPI WriterThread(PVOID Parameter)
{
    ULONG First = (ULONG)(ULONG_PTR)Parameter, Page, Value = 0;

    while (!Stop)
    {
        Value++;
        for (Page = First; Page < TRIM_PAGES; Page += TRIM_WRITERS)
        {
            *(volatile ULONG *)(View + Page * PageSize) = Value;
            LastValue[Page] = Value;
        }
    }
    return 0;
}

static DWORD WINAPI TrimThread(PVOID Parameter)
{
    UNREFERENCED_PARAMETER(Parameter);
    while (!Stop)
        SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
    return 0;
}

START_TEST(WorkingSetTrimDirty)
{
    WCHAR Dir[MAX_PATH], Path[MAX_PATH];
    SYSTEM_INFO Info;
    HANDLE File, Mapping, Threads[TRIM_WRITERS + 1];
    PUCHAR Buffer;
    DWORD Bytes, Mismatches = 0;
    ULONG Page, i;

    GetSystemInfo(&Info);
    PageSize = Info.dwPageSize;
    GetTempPathW(MAX_PATH, Dir);
    GetTempFileNameW(Dir, L"wst", 0, Path);

    File = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    ok(File != INVALID_HANDLE_VALUE, "CreateFileW failed: %lu\n", GetLastError());
    if (File == INVALID_HANDLE_VALUE)
        return;
    SetFilePointer(File, (LONG)(TRIM_PAGES * PageSize), NULL, FILE_BEGIN);
    SetEndOfFile(File);

    Mapping = CreateFileMappingW(File, NULL, PAGE_READWRITE, 0, 0, NULL);
    ok(Mapping != NULL, "CreateFileMappingW failed: %lu\n", GetLastError());
    View = Mapping ? MapViewOfFile(Mapping, FILE_MAP_WRITE, 0, 0, 0) : NULL;
    ok(View != NULL, "MapViewOfFile failed: %lu\n", GetLastError());
    if (View == NULL)
    {
        if (Mapping) CloseHandle(Mapping);
        CloseHandle(File);
        DeleteFileW(Path);
        return;
    }

    for (i = 0; i < TRIM_WRITERS; i++)
        Threads[i] = CreateThread(NULL, 0, WriterThread, (PVOID)(ULONG_PTR)i, 0, NULL);
    Threads[TRIM_WRITERS] = CreateThread(NULL, 0, TrimThread, NULL, 0, NULL);
    Sleep(TRIM_MILLISECONDS);
    Stop = TRUE;
    WaitForMultipleObjects(TRIM_WRITERS + 1, Threads, TRUE, INFINITE);
    for (i = 0; i <= TRIM_WRITERS; i++)
        CloseHandle(Threads[i]);

    ok(UnmapViewOfFile(View), "UnmapViewOfFile failed: %lu\n", GetLastError());
    CloseHandle(Mapping);
    CloseHandle(File);

    /* Read the file around the cache: a write whose Dirty bit was lost never reached it */
    File = CreateFileW(Path, GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_FLAG_NO_BUFFERING, NULL);
    ok(File != INVALID_HANDLE_VALUE, "reopen failed: %lu\n", GetLastError());
    Buffer = VirtualAlloc(NULL, TRIM_PAGES * PageSize, MEM_COMMIT, PAGE_READWRITE);
    if (File != INVALID_HANDLE_VALUE && Buffer)
    {
        ok(ReadFile(File, Buffer, (DWORD)(TRIM_PAGES * PageSize), &Bytes, NULL), "ReadFile failed: %lu\n", GetLastError());
        for (Page = 0; Page < TRIM_PAGES; Page++)
        {
            if (*(PULONG)(Buffer + Page * PageSize) != LastValue[Page])
                Mismatches++;
        }
        ok(Mismatches == 0, "%lu of %u pages lost their last write\n", Mismatches, TRIM_PAGES);
    }
    if (Buffer) VirtualFree(Buffer, 0, MEM_RELEASE);
    if (File != INVALID_HANDLE_VALUE) CloseHandle(File);
    DeleteFileW(Path);
}
