/*
 * PROJECT:     Orosi API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for kernel32!RtlPcToFileHeader
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <windows.h>

typedef PVOID (NTAPI *PFN_RTL_PC_TO_FILE_HEADER)(PVOID PcValue, PVOID *BaseOfImage);

/* Deliberately not static and not inlined: we need an address that really
 * lies inside this module's image. */
PVOID
GetAnAddressInThisImage(VOID)
{
    return (PVOID)(ULONG_PTR)&GetAnAddressInThisImage;
}

START_TEST(RtlPcToFileHeader)
{
    HMODULE hKernel32, hKernelBase, hNtdll;
    PFN_RTL_PC_TO_FILE_HEADER pRtlPcToFileHeader;
    PVOID Base, Ret;

    hKernel32 = GetModuleHandleW(L"kernel32.dll");
    ok(hKernel32 != NULL, "kernel32.dll is not loaded\n");
    if (hKernel32 == NULL)
        return;

    /* Windows 11 exports RtlPcToFileHeader from kernel32 (x64 ordinal 1292,
     * x86 ordinal 1282). It must be reachable by name on every architecture. */
    pRtlPcToFileHeader =
        (PFN_RTL_PC_TO_FILE_HEADER)GetProcAddress(hKernel32, "RtlPcToFileHeader");
    ok(pRtlPcToFileHeader != NULL,
       "kernel32!RtlPcToFileHeader is missing\n");

    /* Windows 11 does NOT export it from kernelbase, on either architecture.
     * Asserting that keeps us from drifting into an export Windows lacks. */
    hKernelBase = GetModuleHandleW(L"kernelbase.dll");
    if (hKernelBase != NULL)
    {
        ok(GetProcAddress(hKernelBase, "RtlPcToFileHeader") == NULL,
           "kernelbase!RtlPcToFileHeader is exported, Windows does not export it\n");
    }
    else
    {
        skip("kernelbase.dll is not loaded\n");
    }

    if (pRtlPcToFileHeader == NULL)
        return;

    /* An address inside this image must resolve to this image's base. */
    Base = (PVOID)(ULONG_PTR)0xdeadbeef;
    Ret = pRtlPcToFileHeader(GetAnAddressInThisImage(), &Base);
    ok(Ret == (PVOID)GetModuleHandleW(NULL),
       "returned %p for a PC in this image, expected %p\n",
       Ret, (PVOID)GetModuleHandleW(NULL));
    ok(Base == (PVOID)GetModuleHandleW(NULL),
       "BaseOfImage is %p for a PC in this image, expected %p\n",
       Base, (PVOID)GetModuleHandleW(NULL));

    /* An address inside another loaded module must resolve to that module. */
    hNtdll = GetModuleHandleW(L"ntdll.dll");
    ok(hNtdll != NULL, "ntdll.dll is not loaded\n");
    if (hNtdll != NULL)
    {
        PVOID PcInNtdll = (PVOID)GetProcAddress(hNtdll, "RtlPcToFileHeader");
        ok(PcInNtdll != NULL, "ntdll!RtlPcToFileHeader is missing\n");
        if (PcInNtdll != NULL)
        {
            Base = (PVOID)(ULONG_PTR)0xdeadbeef;
            Ret = pRtlPcToFileHeader(PcInNtdll, &Base);
            ok(Ret == (PVOID)hNtdll,
               "returned %p for a PC in ntdll, expected %p\n", Ret, (PVOID)hNtdll);
            ok(Base == (PVOID)hNtdll,
               "BaseOfImage is %p for a PC in ntdll, expected %p\n",
               Base, (PVOID)hNtdll);
        }
    }

    /* An address in no image at all must report no image, not the last one. */
    Base = (PVOID)(ULONG_PTR)0xdeadbeef;
    Ret = pRtlPcToFileHeader((PVOID)(ULONG_PTR)0x10, &Base);
    ok(Ret == NULL, "returned %p for a PC in no image, expected NULL\n", Ret);
    ok(Base == NULL, "BaseOfImage is %p for a PC in no image, expected NULL\n", Base);
}
