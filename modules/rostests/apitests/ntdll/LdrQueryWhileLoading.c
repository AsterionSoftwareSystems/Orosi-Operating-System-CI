/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Module queries do not wait for a thread that is inside the loader
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

#define WAIT_TIME   5000
#define RUN_TIME    3000

static HMODULE s_hKernel32, s_hNtdll;
static HANDLE s_hMutex, s_hInside, s_hDone;
static volatile LONG s_Stop, s_Errors, s_Loads;

static int QueryProcAddress(void)
{
    return GetProcAddress(s_hKernel32, "CreateFileW") != NULL;
}

static int QueryForwarder(void)
{
    return GetProcAddress(s_hKernel32, "HeapAlloc") == GetProcAddress(s_hNtdll, "RtlAllocateHeap");
}

static int QueryMissingExport(void)
{
    SetLastError(0xdeadbeef);
    return !GetProcAddress(s_hKernel32, "NoSuchFunction") && GetLastError() == ERROR_PROC_NOT_FOUND;
}

static int QueryOrdinal(void)
{
    PIMAGE_EXPORT_DIRECTORY Exports;
    ULONG Size;

    Exports = RtlImageDirectoryEntryToData(s_hNtdll, TRUE, IMAGE_DIRECTORY_ENTRY_EXPORT, &Size);
    return GetProcAddress(s_hNtdll, (LPCSTR)(ULONG_PTR)(Exports->Base + Exports->NumberOfFunctions - 1)) != NULL;
}

static int QueryHandle(void)
{
    return GetModuleHandleW(L"kernel32.dll") == s_hKernel32 && GetModuleHandleW(L"KERNEL32") == s_hKernel32;
}

static int QueryHandleByPath(void)
{
    WCHAR Path[MAX_PATH];

    GetSystemDirectoryW(Path, ARRAYSIZE(Path));
    wcscat(Path, L"\\kernel32.dll");
    return GetModuleHandleW(Path) == s_hKernel32;
}

static int QueryMissingHandle(void)
{
    SetLastError(0xdeadbeef);
    return !GetModuleHandleW(L"nosuchmodule.dll") && GetLastError() == ERROR_MOD_NOT_FOUND;
}

static int QueryHandleByAddress(void)
{
    HMODULE Module = NULL;

    return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                              (LPCWSTR)QueryHandleByAddress, &Module) && Module == GetModuleHandleW(NULL);
}

static int QueryFileName(void)
{
    WCHAR Path[MAX_PATH], Short[4];

    return GetModuleFileNameW(s_hKernel32, Path, ARRAYSIZE(Path)) == wcslen(Path) &&
           !_wcsicmp(wcsrchr(Path, L'\\') + 1, L"kernel32.dll") &&
           GetModuleFileNameW(s_hKernel32, Short, ARRAYSIZE(Short)) == ARRAYSIZE(Short) &&
           GetLastError() == ERROR_INSUFFICIENT_BUFFER;
}

static int QueryHeader(void)
{
    PVOID Base = NULL;

    return RtlPcToFileHeader((PVOID)QueryHeader, &Base) == GetModuleHandleW(NULL) && Base == GetModuleHandleW(NULL);
}

static const struct
{
    PCSTR Name;
    int (*Function)(void);
} s_Queries[] =
{
    { "GetProcAddress", QueryProcAddress },
    { "GetProcAddress, forwarder", QueryForwarder },
    { "GetProcAddress, missing export", QueryMissingExport },
    { "GetProcAddress, ordinal", QueryOrdinal },
    { "GetModuleHandle", QueryHandle },
    { "GetModuleHandle, path", QueryHandleByPath },
    { "GetModuleHandle, missing module", QueryMissingHandle },
    { "GetModuleHandleEx, address", QueryHandleByAddress },
    { "GetModuleFileName", QueryFileName },
    { "RtlPcToFileHeader", QueryHeader },
};

static int (*s_Query)(void);
static volatile LONG s_Result;

/* Holds the mutex that the thread in the loader waits for, and queries modules */
static DWORD WINAPI MutexThread(PVOID Parameter)
{
    WaitForSingleObject(s_hMutex, INFINITE);
    SetEvent(s_hInside);
    WaitForSingleObject((HANDLE)Parameter, INFINITE);
    s_Result = s_Query();
    ReleaseMutex(s_hMutex);
    SetEvent(s_hDone);
    return 0;
}

static void Test_LockOrder(int Query)
{
    HANDLE Thread, Go;
    ULONG_PTR Cookie = 0;
    DWORD Wait;

    s_Query = s_Queries[Query].Function;
    s_Result = -1;
    ResetEvent(s_hInside);
    ResetEvent(s_hDone);
    Go = CreateEventW(NULL, TRUE, FALSE, NULL);
    Thread = CreateThread(NULL, 0, MutexThread, Go, 0, NULL);
    WaitForSingleObject(s_hInside, INFINITE);

    ok_ntstatus(LdrLockLoaderLock(0, NULL, &Cookie), STATUS_SUCCESS);
    SetEvent(Go);
    Wait = WaitForSingleObject(s_hMutex, WAIT_TIME);
    ok(Wait == WAIT_OBJECT_0, "%s waits for the loader\n", s_Queries[Query].Name);
    if (Wait == WAIT_OBJECT_0)
        ReleaseMutex(s_hMutex);
    LdrUnlockLoaderLock(0, Cookie);

    WaitForSingleObject(s_hDone, INFINITE);
    ok(s_Result == 1, "%s: wrong result %ld\n", s_Queries[Query].Name, s_Result);
    WaitForSingleObject(Thread, INFINITE);
    CloseHandle(Thread);
    CloseHandle(Go);
}

static DWORD WINAPI QueryThread(PVOID Parameter)
{
    ULONG i;

    while (!s_Stop)
    {
        for (i = 0; i < ARRAYSIZE(s_Queries); i++)
        {
            if (!s_Queries[i].Function())
                InterlockedIncrement(&s_Errors);
        }
    }
    return 0;
}

static DWORD WINAPI LoadThread(PVOID Parameter)
{
    HMODULE Module;

    while (!s_Stop)
    {
        Module = LoadLibraryW(Parameter);
        if (!Module || GetProcAddress(Module, "NoSuchFunction") || !FreeLibrary(Module))
            InterlockedIncrement(&s_Errors);
        InterlockedIncrement(&s_Loads);
    }
    return 0;
}

static void Test_Concurrency(void)
{
    HANDLE Threads[5];
    ULONG i;

    Threads[0] = CreateThread(NULL, 0, LoadThread, L"version.dll", 0, NULL);
    Threads[1] = CreateThread(NULL, 0, LoadThread, L"winmm.dll", 0, NULL);
    for (i = 2; i < ARRAYSIZE(Threads); i++)
        Threads[i] = CreateThread(NULL, 0, QueryThread, NULL, 0, NULL);
    Sleep(RUN_TIME);
    s_Stop = TRUE;
    ok(WaitForMultipleObjects(ARRAYSIZE(Threads), Threads, TRUE, 30000) == WAIT_OBJECT_0, "the threads hang\n");
    ok(s_Errors == 0, "%ld wrong answers\n", s_Errors);
    ok(s_Loads > 10, "only %ld loads\n", s_Loads);
    for (i = 0; i < ARRAYSIZE(Threads); i++)
        CloseHandle(Threads[i]);
}

/* What a load brought in goes away with it */
static void Test_Unload(void)
{
    static const PCWSTR Names[] = { L"winmm.dll", L"msacm32.dll" };
    BOOL Before[ARRAYSIZE(Names)];
    HMODULE Module;
    ULONG i;

    for (i = 0; i < ARRAYSIZE(Names); i++)
        Before[i] = GetModuleHandleW(Names[i]) != NULL;
    Module = LoadLibraryW(Names[0]);
    ok(Module != NULL, "LoadLibraryW failed with %lu\n", GetLastError());
    ok(GetModuleHandleW(Names[0]) == Module, "the loaded module is not found\n");
    ok(FreeLibrary(Module), "FreeLibrary failed with %lu\n", GetLastError());
    for (i = 0; i < ARRAYSIZE(Names); i++)
        ok((GetModuleHandleW(Names[i]) != NULL) == Before[i], "%ls is still loaded\n", Names[i]);
}

START_TEST(LdrQueryWhileLoading)
{
    ULONG i;

    s_hKernel32 = GetModuleHandleW(L"kernel32.dll");
    s_hNtdll = GetModuleHandleW(L"ntdll.dll");
    s_hMutex = CreateMutexW(NULL, FALSE, NULL);
    s_hInside = CreateEventW(NULL, TRUE, FALSE, NULL);
    s_hDone = CreateEventW(NULL, TRUE, FALSE, NULL);

    Test_Unload();
    for (i = 0; i < ARRAYSIZE(s_Queries); i++)
        Test_LockOrder(i);
    Test_Concurrency();
    Test_Unload();

    CloseHandle(s_hDone);
    CloseHandle(s_hInside);
    CloseHandle(s_hMutex);
}
