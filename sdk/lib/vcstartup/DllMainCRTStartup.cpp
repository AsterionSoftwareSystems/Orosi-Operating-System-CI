/*
 * PROJECT:     LiberNT CRT library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     DLL entry point for modules on the Universal CRT
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <corecrt_startup.h>
#include <vcruntime_startup.h>
#include <internal_shared.h>
#include <windows.h>

extern "C" BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID);
extern "C" int __cdecl __scrt_execute_module_onexit(void);

static bool crt_initialized;

static BOOL process_attach()
{
    __security_init_cookie();
    __isa_available_init();

    if (!__vcrt_initialize())
        return FALSE;

    if (!__acrt_initialize())
    {
        __vcrt_uninitialize(false);
        return FALSE;
    }

    if (_initterm_e(__xi_a, __xi_z) != 0)
    {
        __vcrt_uninitialize(false);
        return FALSE;
    }

    _initterm(__xc_a, __xc_z);
    crt_initialized = true;
    return TRUE;
}

static void process_detach(bool terminating)
{
    if (!crt_initialized)
        return;

    crt_initialized = false;
    // The module's own atexit table (see _onexit.c), then the pre-terminators and terminators.
    __scrt_execute_module_onexit();
    _initterm(__xp_a, __xp_z);
    _initterm(__xt_a, __xt_z);
    __vcrt_uninitialize(terminating);
}

// DLL_THREAD_ATTACH and DLL_THREAD_DETACH go straight to DllMain: ucrtbase.dll takes them in
// its own DllMain, and the vcruntime frees its per-thread data from a TLS callback.
extern "C" BOOL WINAPI DllMainCRTStartup(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    if (reason == DLL_PROCESS_ATTACH && !process_attach())
        return FALSE;

    BOOL result = DllMain(instance, reason, reserved);

    if (reason == DLL_PROCESS_ATTACH && !result)
    {
        DllMain(instance, DLL_PROCESS_DETACH, reserved);
        process_detach(false);
    }
    else if (reason == DLL_PROCESS_DETACH)
    {
        process_detach(reserved != nullptr);
    }

    return result;
}
