/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Loading and unloading a DLL again and again keeps the heap level and its thread data fresh
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"
#include <winuser.h>

#define ROUNDS 100

typedef ULONG (WINAPI *PFN_EXCHANGE)(PVOID *, ULONG);
typedef ULONG (WINAPI *PFN_INDEX)(VOID);

static HANDLE s_hGo, s_hDone;
static PFN_EXCHANGE volatile s_pfnExchange;
static ULONG s_Seen;
static PVOID s_ProgramBlock;

static DWORD WINAPI Worker(PVOID Parameter)
{
    while (WaitForSingleObject(s_hGo, INFINITE) == WAIT_OBJECT_0 && s_pfnExchange)
    {
        s_Seen = s_pfnExchange(NtCurrentTeb()->ThreadLocalStoragePointer, 0x5678);
        SetEvent(s_hDone);
    }
    return 0;
}

static ULONG CountBlocks(void)
{
    PROCESS_HEAP_ENTRY Entry = { NULL };
    ULONG Count = 0;

    HeapLock(GetProcessHeap());
    while (HeapWalk(GetProcessHeap(), &Entry))
    {
        if (Entry.wFlags & PROCESS_HEAP_ENTRY_BUSY)
            Count++;
    }
    HeapUnlock(GetProcessHeap());
    return Count;
}

static BOOL ExtractDll(PCWSTR Path)
{
    HRSRC hResource = FindResourceW(NULL, MAKEINTRESOURCEW(106), MAKEINTRESOURCEW(10));
    HGLOBAL hGlobal = hResource ? LoadResource(NULL, hResource) : NULL;
    HANDLE hFile;
    DWORD Written;
    BOOL Ret;

    if (!hGlobal)
        return FALSE;
    hFile = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;
    Ret = WriteFile(hFile, LockResource(hGlobal), SizeofResource(NULL, hResource), &Written, NULL);
    CloseHandle(hFile);
    return Ret;
}

static BOOL Round(PCWSTR Path)
{
    HMODULE hModule = LoadLibraryW(Path);
    PFN_EXCHANGE pfnExchange;
    PFN_INDEX pfnIndex;
    PVOID *TlsVector;
    ULONG Index;

    ok(hModule != NULL, "LoadLibraryW failed with %lu\n", GetLastError());
    if (!hModule)
        return FALSE;

    pfnExchange = (PFN_EXCHANGE)GetProcAddress(hModule, "ExchangeTlsValue");
    pfnIndex = (PFN_INDEX)GetProcAddress(hModule, "GetTlsIndex");
    ok(pfnExchange && pfnIndex, "A function is missing\n");
    if (!pfnExchange || !pfnIndex)
        return FALSE;

    Index = pfnIndex();
    TlsVector = NtCurrentTeb()->ThreadLocalStoragePointer;
    if (Index == MAXULONG || !TlsVector || !TlsVector[Index] || TlsVector[Index] == s_ProgramBlock)
    {
        ok(FALSE, "The DLL has no thread data of its own, index %lx\n", Index);
        return FALSE;
    }

    ok_hex(pfnExchange(TlsVector, 0x9abc), 0x1234);
    s_pfnExchange = pfnExchange;
    SetEvent(s_hGo);
    ok(WaitForSingleObject(s_hDone, 10000) == WAIT_OBJECT_0, "The other thread did not answer\n");
    ok_hex(s_Seen, 0x1234);
    ok_hex(pfnExchange(TlsVector, 0), 0x9abc);
    ok(FreeLibrary(hModule), "FreeLibrary failed with %lu\n", GetLastError());
    return TRUE;
}

START_TEST(LdrUnloadMemory)
{
    WCHAR Directory[MAX_PATH], Path[MAX_PATH];
    HANDLE hThread;
    ULONG Before, After, i;

    GetTempPathW(ARRAYSIZE(Directory), Directory);
    if (!GetTempFileNameW(Directory, L"ltl", 0, Path) || !ExtractDll(Path))
    {
        skip("Cannot extract the test DLL: %lu\n", GetLastError());
        return;
    }

    s_hGo = CreateEventW(NULL, FALSE, FALSE, NULL);
    s_hDone = CreateEventW(NULL, FALSE, FALSE, NULL);
    hThread = CreateThread(NULL, 0, Worker, NULL, 0, NULL);
    ok(hThread != NULL, "CreateThread failed with %lu\n", GetLastError());

    if (NtCurrentTeb()->ThreadLocalStoragePointer)
        s_ProgramBlock = *(PVOID *)NtCurrentTeb()->ThreadLocalStoragePointer;

    for (i = 0; i < 10 && Round(Path); i++);
    if (i == 10)
    {
        Before = CountBlocks();
        for (i = 0; i < ROUNDS && Round(Path); i++);
        After = CountBlocks();
        ok(After < Before + ROUNDS / 2, "The heap went from %lu to %lu blocks\n", Before, After);
    }

    s_pfnExchange = NULL;
    SetEvent(s_hGo);
    WaitForSingleObject(hThread, 10000);
    CloseHandle(hThread);
    CloseHandle(s_hGo);
    CloseHandle(s_hDone);
    DeleteFileW(Path);
}
