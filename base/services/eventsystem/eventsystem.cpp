/*
 * PROJECT:     LiberNT COM+ Event System service
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     EventSystem service hosted by svchost (es.dll)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */
#include "../svchostsvc.hpp"

static SvchostService g_Service;

extern "C" VOID WINAPI ServiceMain(DWORD, LPWSTR *)
{
    g_Service.Run(L"EventSystem", NULL, NULL, NULL);
}

extern "C" BOOL WINAPI DllMain(HINSTANCE hInstance, DWORD Reason, LPVOID)
{
    if (Reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(hInstance);
    return TRUE;
}
