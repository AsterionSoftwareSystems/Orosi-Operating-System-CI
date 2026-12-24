/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Module queries do not wait for a thread that is inside the loader
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

#include <pseh/pseh2.h>

#define WAIT_TIME   5000
#define RUN_TIME    3000

static HMODULE s_hKernel32, s_hNtdll;
static HANDLE s_hMutex, s_hInside, s_hDone;
static volatile LONG s_Stop, s_Errors, s_Loads, s_Found;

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

/* Asks for a module that comes and goes; "not there" is a good answer at any step */
static DWORD WINAPI MovingThread(PVOID Parameter)
{
    WCHAR Path[MAX_PATH];
    HMODULE Module;
    DWORD Length;

    while (!s_Stop)
    {
        Module = GetModuleHandleW(Parameter);
        if (!Module)
            continue;
        GetProcAddress(Module, "GetFileVersionInfoW");
        GetProcAddress(Module, "NoSuchFunction");
        Length = GetModuleFileNameW(Module, Path, ARRAYSIZE(Path));
        if (Length && Length != wcslen(Path))
            InterlockedIncrement(&s_Errors);
        InterlockedIncrement(&s_Found);
    }
    return 0;
}

static DWORD WINAPI LoadThread(PVOID Parameter)
{
    HMODULE Module;

    while (!s_Stop)
    {
        Module = LoadLibraryW(Parameter);
        /* Gives the others a chance to find it */
        if (s_Loads & 1)
            Sleep(1);
        if (!Module || GetProcAddress(Module, "NoSuchFunction") || !FreeLibrary(Module))
            InterlockedIncrement(&s_Errors);
        InterlockedIncrement(&s_Loads);
    }
    return 0;
}

static void Test_Concurrency(void)
{
    HANDLE Threads[7];
    ULONG i;

    Threads[0] = CreateThread(NULL, 0, LoadThread, L"version.dll", 0, NULL);
    Threads[1] = CreateThread(NULL, 0, LoadThread, L"winmm.dll", 0, NULL);
    Threads[2] = CreateThread(NULL, 0, MovingThread, L"version.dll", 0, NULL);
    Threads[3] = CreateThread(NULL, 0, MovingThread, L"version.dll", 0, NULL);
    for (i = 4; i < ARRAYSIZE(Threads); i++)
        Threads[i] = CreateThread(NULL, 0, QueryThread, NULL, 0, NULL);
    Sleep(RUN_TIME);
    s_Stop = TRUE;
    ok(WaitForMultipleObjects(ARRAYSIZE(Threads), Threads, TRUE, 30000) == WAIT_OBJECT_0, "the threads hang\n");
    ok(s_Errors == 0, "%ld wrong answers\n", s_Errors);
    ok(s_Loads > 10, "only %ld loads\n", s_Loads);
    ok(s_Found > 10, "version.dll was only found %ld times\n", s_Found);
    for (i = 0; i < ARRAYSIZE(Threads); i++)
        CloseHandle(Threads[i]);
}

static volatile LONG s_Armed;
static DWORD s_HandlerWait;

static DWORD WINAPI AskThread(PVOID Parameter)
{
    WaitForSingleObject((HANDLE)Parameter, INFINITE);
    s_Result = QueryFileName() && QueryProcAddress() && QueryHeader();
    SetEvent(s_hDone);
    return 0;
}

static LONG WINAPI FaultHandler(PEXCEPTION_POINTERS Pointers)
{
    if (Pointers->ExceptionRecord->ExceptionCode == STATUS_ACCESS_VIOLATION && InterlockedExchange(&s_Armed, FALSE))
    {
        SetEvent(s_hInside);
        s_HandlerWait = WaitForSingleObject(s_hDone, WAIT_TIME);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

/* An exception handler that runs because of a bad buffer does not run under a lock of the loader */
static void Test_BadBuffer(void)
{
    HANDLE Thread;
    PVOID Handler;

    ResetEvent(s_hInside);
    ResetEvent(s_hDone);
    s_Result = -1;
    s_HandlerWait = WAIT_FAILED;
    Thread = CreateThread(NULL, 0, AskThread, s_hInside, 0, NULL);
    Handler = AddVectoredExceptionHandler(TRUE, FaultHandler);
    s_Armed = TRUE;
    _SEH2_TRY
    {
        GetModuleFileNameW(s_hKernel32, (PWSTR)(ULONG_PTR)16, MAX_PATH);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
    }
    _SEH2_END;
    RemoveVectoredExceptionHandler(Handler);

    ok(!s_Armed, "the handler did not run\n");
    ok(s_HandlerWait == WAIT_OBJECT_0, "queries wait while the handler runs: %lu\n", s_HandlerWait);
    SetEvent(s_hInside);
    WaitForSingleObject(Thread, INFINITE);
    ok(s_Result == 1, "wrong result %ld\n", s_Result);
    CloseHandle(Thread);
}

extern BOOL (WINAPI *g_DllMainHook)(HINSTANCE hDllHandle, DWORD dwReason, LPVOID lpvReserved);
BOOL extract_resource(const WCHAR* Filename, LPCWSTR ResourceName);

static WCHAR s_LoadingPath[MAX_PATH];
static HMODULE s_hLoading;
static ULONG s_Returned;
static volatile LONG s_Started;

static int LoadingHandle(void)
{
    return GetModuleHandleW(wcsrchr(s_LoadingPath, L'\\') + 1) == s_hLoading;
}

static int LoadingFileName(void)
{
    WCHAR Path[MAX_PATH];

    return GetModuleFileNameW(s_hLoading, Path, ARRAYSIZE(Path)) != 0;
}

static int LoadingHeader(void)
{
    PVOID Base = NULL;

    return RtlPcToFileHeader((PCHAR)s_hLoading + 0x1000, &Base) == s_hLoading && Base == s_hLoading;
}

static int LoadingProcAddress(void)
{
    return GetProcAddress(s_hLoading, "NoSuchFunction") == NULL;
}

/* GetProcAddress waits until DllMain is through, the others answer */
static const struct
{
    PCSTR Name;
    int (*Function)(void);
    BOOL Waits;
} s_LoadingQueries[] =
{
    { "GetModuleHandle", LoadingHandle, FALSE },
    { "GetModuleFileName", LoadingFileName, FALSE },
    { "RtlPcToFileHeader", LoadingHeader, FALSE },
    { "GetProcAddress", LoadingProcAddress, TRUE },
};
static HANDLE s_LoadingThreads[ARRAYSIZE(s_LoadingQueries)];
static volatile LONG s_LoadingResults[ARRAYSIZE(s_LoadingQueries)];

static DWORD WINAPI LoadingThread(PVOID Parameter)
{
    InterlockedIncrement(&s_Started);
    WaitForSingleObject(s_hInside, INFINITE);
    s_LoadingResults[(ULONG_PTR)Parameter] = s_LoadingQueries[(ULONG_PTR)Parameter].Function();
    return 0;
}

static BOOL WINAPI LoadingDllMain(HINSTANCE hDllHandle, DWORD dwReason, LPVOID lpvReserved)
{
    ULONG i;

    if (dwReason == DLL_PROCESS_ATTACH)
    {
        s_hLoading = hDllHandle;
        SetEvent(s_hInside);
        Sleep(1500);
        for (i = 0; i < ARRAYSIZE(s_LoadingThreads); i++)
        {
            /* A thread cannot end while this one is in DllMain, but its result is there */
            if (s_LoadingResults[i] != -1)
                s_Returned |= 1 << i;
        }
    }
    return TRUE;
}

static void Test_DllMain(void)
{
    WCHAR Directory[MAX_PATH];
    HMODULE Module;
    ULONG i;

    GetTempPathW(ARRAYSIZE(Directory), Directory);
    GetTempFileNameW(Directory, L"ldrq", 0, s_LoadingPath);
    if (!extract_resource(s_LoadingPath, (LPCWSTR)101))
        return;

    ResetEvent(s_hInside);
    for (i = 0; i < ARRAYSIZE(s_LoadingThreads); i++)
    {
        s_LoadingResults[i] = -1;
        s_LoadingThreads[i] = CreateThread(NULL, 0, LoadingThread, (PVOID)(ULONG_PTR)i, 0, NULL);
    }
    /* A thread needs the loader lock to start */
    while (s_Started != ARRAYSIZE(s_LoadingThreads))
        Sleep(10);
    g_DllMainHook = LoadingDllMain;
    Module = LoadLibraryW(s_LoadingPath);
    ok(Module != NULL && Module == s_hLoading, "LoadLibraryW returned %p, error %lu\n", Module, GetLastError());
    SetEvent(s_hInside);

    ok(WaitForMultipleObjects(ARRAYSIZE(s_LoadingThreads), s_LoadingThreads, TRUE, 30000) == WAIT_OBJECT_0,
       "the threads hang\n");
    for (i = 0; i < ARRAYSIZE(s_LoadingThreads); i++)
    {
        ok(!!(s_Returned & (1 << i)) != s_LoadingQueries[i].Waits, "%s %s for DllMain\n",
           s_LoadingQueries[i].Name, s_LoadingQueries[i].Waits ? "does not wait" : "waits");
        ok(s_LoadingResults[i] == 1, "%s: wrong result %ld\n", s_LoadingQueries[i].Name, s_LoadingResults[i]);
        CloseHandle(s_LoadingThreads[i]);
    }
    if (Module)
        FreeLibrary(Module);
    g_DllMainHook = NULL;
    DeleteFileW(s_LoadingPath);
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
    Test_BadBuffer();
    Test_DllMain();
    Test_Concurrency();
    Test_Unload();

    CloseHandle(s_hDone);
    CloseHandle(s_hInside);
    CloseHandle(s_hMutex);
}
