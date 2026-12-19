/*
 * PROJECT:     Orosi netapi32.dll API Tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     NetUseEnum, NetUseGetInfo, NetUseAdd and NetUseDel
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <lm.h>

#define TEST_DRIVE      L"Y:"
#define TEST_TARGET     L"\Device\smb2rdr\;Y:\orosihost\orosishare"

static BOOL DriveFree(VOID)
{
    WCHAR buf[MAX_PATH];

    return !QueryDosDeviceW(TEST_DRIVE, buf, ARRAYSIZE(buf));
}

START_TEST(NetUse)
{
    NET_API_STATUS status;
    LPBYTE buf = NULL;
    DWORD read, total, parm = 0, i;
    USE_INFO_1 add1;

    status = NetUseEnum(NULL, 1, &buf, MAX_PREFERRED_LENGTH, &read, &total, NULL);
    if (status == RPC_S_SERVER_UNAVAILABLE || status == RPC_S_UNKNOWN_IF || status == ERROR_SERVICE_NOT_ACTIVE)
    {
        skip("The workstation service is not running (%lu)\n", status);
        return;
    }
    ok(status == NERR_Success, "NetUseEnum(1) returned %lu\n", status);
    if (status == NERR_Success)
    {
        ok(read == total, "read %lu total %lu\n", read, total);
        NetApiBufferFree(buf);
    }

    /* A level that does not exist */
    buf = NULL;
    status = NetUseEnum(NULL, 3, &buf, MAX_PREFERRED_LENGTH, &read, &total, NULL);
    ok(status == ERROR_INVALID_LEVEL, "NetUseEnum(3) returned %lu\n", status);
    status = NetUseGetInfo(NULL, TEST_DRIVE, 3, &buf);
    ok(status == ERROR_INVALID_LEVEL, "NetUseGetInfo(3) returned %lu\n", status);
    status = NetUseAdd(NULL, 3, (LPBYTE)&add1, &parm);
    ok(status == ERROR_INVALID_LEVEL, "NetUseAdd(3) returned %lu\n", status);

    if (!DriveFree())
    {
        skip("%S is in use\n", TEST_DRIVE);
        return;
    }

    /* Nothing is connected: an honest not-found, never success */
    status = NetUseGetInfo(NULL, TEST_DRIVE, 1, &buf);
    ok(status == NERR_UseNotFound, "NetUseGetInfo of an unconnected drive returned %lu\n", status);
    status = NetUseDel(NULL, TEST_DRIVE, 0);
    ok(status == NERR_UseNotFound, "NetUseDel of an unconnected drive returned %lu\n", status);
    status = NetUseDel(NULL, L"nonsense", 0);
    ok(status == NERR_UseNotFound, "NetUseDel of a name that is no drive returned %lu\n", status);

    /* A missing remote name */
    ZeroMemory(&add1, sizeof(add1));
    add1.ui1_local = TEST_DRIVE;
    status = NetUseAdd(NULL, 1, (LPBYTE)&add1, &parm);
    ok(status == ERROR_INVALID_PARAMETER, "NetUseAdd without a remote name returned %lu\n", status);

    /* A connection to a server that does not exist fails and leaves no drive behind */
    add1.ui1_remote = L"\\orosi-no-such-host\share";
    add1.ui1_asg_type = USE_DISKDEV;
    status = NetUseAdd(NULL, 1, (LPBYTE)&add1, &parm);
    ok(status != NERR_Success, "NetUseAdd to a missing server succeeded\n");
    ok(DriveFree(), "%S was defined by a failed NetUseAdd\n", TEST_DRIVE);

    /* A drive the redirector owns shows up in the table */
    if (!DefineDosDeviceW(DDD_RAW_TARGET_PATH | DDD_NO_BROADCAST_SYSTEM, TEST_DRIVE, TEST_TARGET))
    {
        skip("DefineDosDevice failed (%lu)\n", GetLastError());
        return;
    }

    buf = NULL;
    status = NetUseEnum(NULL, 2, &buf, MAX_PREFERRED_LENGTH, &read, &total, NULL);
    ok(status == NERR_Success, "NetUseEnum(2) returned %lu\n", status);
    if (status == NERR_Success)
    {
        USE_INFO_2 *p = (USE_INFO_2 *)buf;
        BOOL found = FALSE;

        for (i = 0; i < read; i++)
        {
            if (!_wcsicmp(p[i].ui2_ui1.ui1_local, TEST_DRIVE))
            {
                found = TRUE;
                ok(!_wcsicmp(p[i].ui2_ui1.ui1_remote, L"\\orosihost\orosishare"), "remote %S\n", p[i].ui2_ui1.ui1_remote);
                ok(p[i].ui2_ui1.ui1_status == USE_OK, "status %lu\n", p[i].ui2_ui1.ui1_status);
                ok(p[i].ui2_ui1.ui1_asg_type == USE_DISKDEV, "type %lu\n", p[i].ui2_ui1.ui1_asg_type);
            }
        }
        ok(found, "%S is missing from NetUseEnum\n", TEST_DRIVE);
        NetApiBufferFree(buf);
    }

    buf = NULL;
    status = NetUseGetInfo(NULL, L"y:", 0, &buf);
    ok(status == NERR_Success, "NetUseGetInfo returned %lu\n", status);
    if (status == NERR_Success)
    {
        ok(!_wcsicmp(((USE_INFO_0 *)buf)->ui0_remote, L"\\orosihost\orosishare"), "remote %S\n", ((USE_INFO_0 *)buf)->ui0_remote);
        NetApiBufferFree(buf);
    }

    DefineDosDeviceW(DDD_REMOVE_DEFINITION | DDD_RAW_TARGET_PATH | DDD_EXACT_MATCH_ON_REMOVE | DDD_NO_BROADCAST_SYSTEM,
                     TEST_DRIVE, TEST_TARGET);
    status = NetUseGetInfo(NULL, TEST_DRIVE, 1, &buf);
    ok(status == NERR_UseNotFound, "NetUseGetInfo after removal returned %lu\n", status);
}
