/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Test that a caller without administrator rights can list the devices
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>
#include <winreg.h>
#include <cfgmgr32.h>
#include <initguid.h>
#include <devpkey.h>
#include <devfiltertypes.h>
#include <devquery.h>

DEFINE_GUID(TestClassGuid, 0x6a1c5b1e, 0x3f0d, 0x4c57, 0x9b, 0x52, 0x1d, 0x8e, 0x70, 0x4a, 0x2c, 0x93);
DEFINE_GUID(DiskInterfaceGuid, 0x53f56307, 0xb6bf, 0x11d0, 0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b);
#define TEST_CLASS_KEY L"System\\CurrentControlSet\\Control\\Class\\{6a1c5b1e-3f0d-4c57-9b52-1d8e704a2c93}"

static VOID
TestInterfaceProperties(VOID)
{
    const DEVPROPERTY *Properties = NULL;
    WCHAR Interfaces[2048];
    ULONG Count = 0;
    CONFIGRET cr;
    HRESULT hr;

    cr = CM_Get_Device_Interface_ListW((LPGUID)&DiskInterfaceGuid, NULL, Interfaces, _countof(Interfaces),
                                       CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
    ok(cr == CR_SUCCESS, "CM_Get_Device_Interface_ListW returned 0x%lx\n", cr);
    if (cr != CR_SUCCESS || !*Interfaces)
    {
        skip("No disk interface\n");
        return;
    }

    hr = DevGetObjectProperties(DevObjectTypeDeviceInterface, Interfaces, DevQueryFlagAllProperties, 0, NULL,
                                &Count, &Properties);
    ok(hr == S_OK, "DevGetObjectProperties returned 0x%lx\n", hr);
    ok(Count > 0, "No properties\n");
    if (hr == S_OK)
        DevFreeObjectProperties(Count, Properties);
}

static CONFIGRET
CreateTestClass(VOID)
{
    CONFIGRET cr;
    HKEY Key;

    cr = CM_Open_Class_Key_ExW((LPGUID)&TestClassGuid, NULL, KEY_ALL_ACCESS, RegDisposition_OpenAlways, &Key,
                               CM_OPEN_CLASS_KEY_INSTALLER, NULL);
    if (cr == CR_SUCCESS)
        RegCloseKey(Key);
    return cr;
}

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

        TestInterfaceProperties();
        ok(CreateTestClass() != CR_SUCCESS, "The restricted caller created a class key\n");
    }

    RevertToSelf();

    /* The restricted caller left no key behind and does not limit the callers after it */
    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, TEST_CLASS_KEY, 0, KEY_READ, &Key);
    ok(Error == ERROR_FILE_NOT_FOUND, "Error %ld\n", Error);
    if (Error == ERROR_SUCCESS)
        RegCloseKey(Key);
    cr = CreateTestClass();
    ok(cr == CR_SUCCESS, "CM_Open_Class_Key_ExW returned 0x%lx\n", cr);
    Error = RegDeleteKeyW(HKEY_LOCAL_MACHINE, TEST_CLASS_KEY);
    ok(Error == ERROR_SUCCESS, "Error %ld\n", Error);

    CloseHandle(Thread);
    CloseHandle(Restricted);
    CloseHandle(Process);
}
