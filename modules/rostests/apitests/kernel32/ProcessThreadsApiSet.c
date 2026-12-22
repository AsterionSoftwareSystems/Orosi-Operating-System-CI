/*
 * PROJECT:     Orosi API Tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     The processthreads API set exports every name Windows resolves through it
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

/* Windows resolves api-ms-win-core-processthreads-l1-1-* to kernel32.dll, so kernel32 must export these */
static const PCSTR ProcessThreadsNames[] =
{
    "CreateProcessAsUserW",
    "CreateProcessW",
    "InitializeProcThreadAttributeList",
    "UpdateProcThreadAttribute",
    "DeleteProcThreadAttributeList",
    "TerminateProcess",
    "GetCurrentProcessId",
};

START_TEST(ProcessThreadsApiSet)
{
    HMODULE Kernel32 = GetModuleHandleW(L"kernel32.dll");
    HMODULE ApiSet = LoadLibraryW(L"api-ms-win-core-processthreads-l1-1-0.dll");
    ULONG i;

    ok(Kernel32 != NULL, "kernel32 is not loaded\n");
    ok(ApiSet != NULL, "api-ms-win-core-processthreads-l1-1-0 does not resolve, error %lu\n", GetLastError());
    if (!Kernel32 || !ApiSet)
        return;

    for (i = 0; i < ARRAYSIZE(ProcessThreadsNames); i++)
    {
        ok(GetProcAddress(Kernel32, ProcessThreadsNames[i]) != NULL, "kernel32 does not export %s\n", ProcessThreadsNames[i]);
        ok(GetProcAddress(ApiSet, ProcessThreadsNames[i]) != NULL, "the processthreads API set does not resolve %s\n", ProcessThreadsNames[i]);
    }

    FreeLibrary(ApiSet);
}
