/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     ChangeServiceConfig2/QueryServiceConfig2 level 5 (SERVICE_CONFIG_SERVICE_SID_INFO)
 */

#include "precomp.h"

#define SID_TEST_SERVICE L"OrosiSidInfoTestSvc"

START_TEST(ServiceSidInfo)
{
    SC_HANDLE scm, service;
    SERVICE_SID_INFO info;
    DWORD needed, error;
    BOOL ret;
    static const DWORD types[] = { SERVICE_SID_TYPE_UNRESTRICTED, SERVICE_SID_TYPE_RESTRICTED, SERVICE_SID_TYPE_NONE };
    unsigned i;

    scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!scm)
    {
        skip("Cannot open the service control manager (error %lu)\n", GetLastError());
        return;
    }

    service = OpenServiceW(scm, SID_TEST_SERVICE, DELETE);
    if (service)
    {
        DeleteService(service);
        CloseServiceHandle(service);
        Sleep(500);
    }

    service = CreateServiceW(scm, SID_TEST_SERVICE, SID_TEST_SERVICE, SERVICE_ALL_ACCESS,
            SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START, SERVICE_ERROR_IGNORE,
            L"C:\\Windows\\System32\\cmd.exe", NULL, NULL, NULL, NULL, NULL);
    ok(service != NULL, "CreateServiceW failed with %lu\n", GetLastError());
    if (!service)
    {
        CloseServiceHandle(scm);
        return;
    }

    /* Default: no service SID. */
    ZeroMemory(&info, sizeof(info));
    info.dwServiceSidType = 0xdead;
    needed = 0;
    ret = QueryServiceConfig2W(service, SERVICE_CONFIG_SERVICE_SID_INFO, (LPBYTE)&info, sizeof(info), &needed);
    ok(ret, "QueryServiceConfig2W(level 5) failed with %lu\n", GetLastError());
    ok(info.dwServiceSidType == SERVICE_SID_TYPE_NONE, "default type %#lx\n", info.dwServiceSidType);

    /* Too small a buffer reports the size. */
    SetLastError(0xdeadbeef);
    ret = QueryServiceConfig2W(service, SERVICE_CONFIG_SERVICE_SID_INFO, NULL, 0, &needed);
    error = GetLastError();
    ok(!ret && error == ERROR_INSUFFICIENT_BUFFER, "got ret %d error %lu\n", ret, error);
    ok(needed == sizeof(SERVICE_SID_INFO), "needed %lu\n", needed);

    for (i = 0; i < ARRAY_SIZE(types); ++i)
    {
        info.dwServiceSidType = types[i];
        ret = ChangeServiceConfig2W(service, SERVICE_CONFIG_SERVICE_SID_INFO, &info);
        ok(ret, "ChangeServiceConfig2W(%#lx) failed with %lu\n", types[i], GetLastError());
        ZeroMemory(&info, sizeof(info));
        info.dwServiceSidType = 0xdead;
        ret = QueryServiceConfig2W(service, SERVICE_CONFIG_SERVICE_SID_INFO, (LPBYTE)&info, sizeof(info), &needed);
        ok(ret && info.dwServiceSidType == types[i], "type %#lx read back as %#lx (ret %d)\n", types[i], info.dwServiceSidType, ret);
    }

    /* Only the three documented values are valid. */
    info.dwServiceSidType = 2;
    SetLastError(0xdeadbeef);
    ret = ChangeServiceConfig2W(service, SERVICE_CONFIG_SERVICE_SID_INFO, &info);
    error = GetLastError();
    ok(!ret && error == ERROR_INVALID_PARAMETER, "invalid type: ret %d error %lu\n", ret, error);

    /* Level 12: launch-protected. Default none; the four documented values round trip; 4 is invalid. */
    {
        SERVICE_LAUNCH_PROTECTED_INFO lp;
        static const DWORD levels[] = { SERVICE_LAUNCH_PROTECTED_WINDOWS, SERVICE_LAUNCH_PROTECTED_WINDOWS_LIGHT,
                SERVICE_LAUNCH_PROTECTED_ANTIMALWARE_LIGHT, SERVICE_LAUNCH_PROTECTED_NONE };

        lp.dwLaunchProtected = 0xdead;
        ret = QueryServiceConfig2W(service, SERVICE_CONFIG_LAUNCH_PROTECTED, (LPBYTE)&lp, sizeof(lp), &needed);
        ok(ret && lp.dwLaunchProtected == SERVICE_LAUNCH_PROTECTED_NONE, "default launch protection %#lx (ret %d)\n", lp.dwLaunchProtected, ret);
        for (i = 0; i < ARRAY_SIZE(levels); ++i)
        {
            lp.dwLaunchProtected = levels[i];
            ret = ChangeServiceConfig2W(service, SERVICE_CONFIG_LAUNCH_PROTECTED, &lp);
            ok(ret, "ChangeServiceConfig2W(launch protected %#lx) failed with %lu\n", levels[i], GetLastError());
            lp.dwLaunchProtected = 0xdead;
            ret = QueryServiceConfig2W(service, SERVICE_CONFIG_LAUNCH_PROTECTED, (LPBYTE)&lp, sizeof(lp), &needed);
            ok(ret && lp.dwLaunchProtected == levels[i], "launch protected %#lx read back as %#lx (ret %d)\n", levels[i], lp.dwLaunchProtected, ret);
        }
        lp.dwLaunchProtected = 4;
        SetLastError(0xdeadbeef);
        ret = ChangeServiceConfig2W(service, SERVICE_CONFIG_LAUNCH_PROTECTED, &lp);
        error = GetLastError();
        ok(!ret && error == ERROR_INVALID_PARAMETER, "invalid launch protection: ret %d error %lu\n", ret, error);
    }

    DeleteService(service);
    CloseServiceHandle(service);
    CloseServiceHandle(scm);
}
