/*
 * PROJECT:     LiberNT CRT library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Default DllMain for modules that do not define one
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <windows.h>

// Its own archive member: a module's DllMain is already defined when the linker gets here.
extern "C" BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID)
{
    return TRUE;
}
