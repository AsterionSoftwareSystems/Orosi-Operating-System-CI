/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Built-in services carry the Windows 11 26100 security descriptor (sc sdshow on Windows 11):
 *              SENS, RpcSs and DcomLaunch their own stored one, EventSystem the service default.
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

#include <sddl.h>

static const struct
{
    const WCHAR *Name;
    const WCHAR *Dacl;
}
Win11Services[] =
{
    { L"SENS", L"D:(A;;CCLCSWLOCRRC;;;AU)(A;;CCDCLCSWRPWPDTLOCRSDRCWDWO;;;BA)(A;;CCLCSWRPWPDTLOCR;;;SO)"
               L"(A;;CCLCSWRPWPDTLOCRRC;;;SY)(A;;LCLORC;;;AC)" },
    { L"EventSystem", L"D:(A;;CCLCSWRPWPDTLOCRRC;;;SY)(A;;CCDCLCSWRPWPDTLOCRSDRCWDWO;;;BA)(A;;CCLCSWLOCRRC;;;IU)"
                      L"(A;;CCLCSWLOCRRC;;;SU)" },
    { L"RpcSs", L"D:(A;;CCLCLORC;;;AU)(A;;CCDCLCSWRPWPDTLORCWDWO;;;SY)(A;;CCLCSWRPWPDTLORCWDWO;;;BA)(A;;CCLCLO;;;BU)" },
    { L"DcomLaunch", L"D:(A;;CCLCLORC;;;AU)(A;;CCDCLCSWRPWPDTLORCWDWO;;;SY)(A;;CCLCSWRPWPDTLORCWDWO;;;BA)"
                     L"(A;;CCLCLO;;;BU)" },
};

START_TEST(BuiltinServiceSecurity)
{
    PSECURITY_DESCRIPTOR Expected;
    SC_HANDLE hManager, hService;
    WCHAR *Have, *Want;
    BYTE Buffer[1024];
    DWORD Needed, i;

    hManager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    ok(hManager != NULL, "OpenSCManagerW failed with %lu\n", GetLastError());
    if (!hManager)
        return;

    for (i = 0; i < ARRAYSIZE(Win11Services); i++)
    {
        hService = OpenServiceW(hManager, Win11Services[i].Name, READ_CONTROL);
        if (!hService && GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST)
        {
            skip("%ls is not installed\n", Win11Services[i].Name);
            continue;
        }
        ok(hService != NULL, "OpenServiceW(%ls) failed with %lu\n", Win11Services[i].Name, GetLastError());
        if (!hService)
            continue;

        Have = Want = NULL;
        Expected = NULL;
        ZeroMemory(Buffer, sizeof(Buffer));
        /* Both DACLs go through the same converter, so only the ACEs are compared */
        if (QueryServiceObjectSecurity(hService, DACL_SECURITY_INFORMATION, Buffer, sizeof(Buffer), &Needed) &&
            ConvertSecurityDescriptorToStringSecurityDescriptorW(Buffer, SDDL_REVISION_1, DACL_SECURITY_INFORMATION,
                                                                 &Have, NULL) &&
            ConvertStringSecurityDescriptorToSecurityDescriptorW(Win11Services[i].Dacl, SDDL_REVISION_1, &Expected,
                                                                 NULL) &&
            ConvertSecurityDescriptorToStringSecurityDescriptorW(Expected, SDDL_REVISION_1, DACL_SECURITY_INFORMATION,
                                                                 &Want, NULL))
        {
            ok(!wcscmp(Have, Want), "%ls DACL %ls, expected %ls\n", Win11Services[i].Name, Have, Want);
        }
        else
        {
            ok(FALSE, "Reading the %ls DACL failed: %lu\n", Win11Services[i].Name, GetLastError());
        }
        LocalFree(Have);
        LocalFree(Want);
        LocalFree(Expected);
        CloseServiceHandle(hService);
    }

    CloseServiceHandle(hManager);
}
