/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Test that a caller without administrator rights can list the devices
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>
#include <winreg.h>
#include <cfgmgr32.h>

START_TEST(DeviceIdListUser)
{
    BYTE AdminSid[SECURITY_MAX_SID_SIZE];
    SID_AND_ATTRIBUTES Disable = { AdminSid, 0 };
    DWORD SidSize = sizeof(AdminSid);
    HANDLE Process, Restricted, Thread;
    ULONG Length = 0;
    CONFIGRET cr;
    PWSTR List;
    HKEY Key;
    LONG Error;

    if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, AdminSid, &SidSize) ||
        !OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &Process))
    {
        skip("No token (%lu)\n", GetLastError());
        return;
    }
    ok(CreateRestrictedToken(Process, DISABLE_MAX_PRIVILEGE, 1, &Disable, 0, NULL, 0, NULL, &Restricted),
       "CreateRestrictedToken failed (%lu)\n", GetLastError());
    ok(DuplicateTokenEx(Restricted, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &Thread),
       "DuplicateTokenEx failed (%lu)\n", GetLastError());

    /* cfgmgr32 keeps its registry handles, so its first call has to be the restricted one */
    ok(SetThreadToken(NULL, Thread), "SetThreadToken failed (%lu)\n", GetLastError());

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"System\\CurrentControlSet\\Enum", 0, KEY_ALL_ACCESS, &Key);
    if (Error == ERROR_SUCCESS)
    {
        RegCloseKey(Key);
        skip("The restricted caller has full access\n");
    }
    else
    {
        ok(Error == ERROR_ACCESS_DENIED, "Error %ld\n", Error);
        cr = CM_Get_Device_ID_List_SizeW(&Length, NULL, CM_GETIDLIST_FILTER_NONE);
        ok(cr == CR_SUCCESS, "CM_Get_Device_ID_List_SizeW returned 0x%lx\n", cr);
        ok(Length > 1, "Length %lu\n", Length);

        List = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (Length + 1) * sizeof(WCHAR));
        if (List)
        {
            cr = CM_Get_Device_ID_ListW(NULL, List, Length, CM_GETIDLIST_FILTER_NONE);
            ok(cr == CR_SUCCESS, "CM_Get_Device_ID_ListW returned 0x%lx\n", cr);
            ok(*List != UNICODE_NULL, "The list is empty\n");
            HeapFree(GetProcessHeap(), 0, List);
        }
    }

    RevertToSelf();
    CloseHandle(Thread);
    CloseHandle(Restricted);
    CloseHandle(Process);
}
