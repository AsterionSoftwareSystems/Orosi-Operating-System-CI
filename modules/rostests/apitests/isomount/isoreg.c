/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests the class registration that makes .iso and .img files mountable
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>
#include <windows.h>

#define MOUNT_CLSID L"{9ab3b1c9-3225-4bb4-93b6-bfb3c0d93743}"

static void check_value(HKEY root, const WCHAR *key, const WCHAR *name, const WCHAR *expected)
{
    WCHAR buf[MAX_PATH];
    DWORD size = sizeof(buf), type = 0;
    LONG ret = RegGetValueW(root, key, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, &type, buf, &size);

    ok(ret == ERROR_SUCCESS, "%ls\\%ls: error %ld\n", key, name ? name : L"(Default)", ret);
    if (!ret)
        ok(!lstrcmpiW(buf, expected), "%ls\\%ls is %ls, expected %ls\n", key, name ? name : L"(Default)", buf, expected);
}

static void check_extension(const WCHAR *ext)
{
    WCHAR key[64];

    check_value(HKEY_CLASSES_ROOT, ext, NULL, L"Windows.IsoFile");
    wsprintfW(key, L"%s\\OpenWithProgids", ext);
    ok(RegGetValueW(HKEY_CLASSES_ROOT, key, L"Windows.IsoFile", RRF_RT_ANY, NULL, NULL, NULL) == ERROR_SUCCESS,
       "%ls lists the ProgID\n", key);
}

START_TEST(isoreg)
{
    check_extension(L".iso");
    check_extension(L".img");
    check_value(HKEY_CLASSES_ROOT, L"Windows.IsoFile", NULL, L"Disc Image File");
    check_value(HKEY_CLASSES_ROOT, L"Windows.IsoFile\\shell", NULL, L"mount");
    check_value(HKEY_CLASSES_ROOT, L"Windows.IsoFile\\shell\\mount", L"ExplorerCommandHandler", MOUNT_CLSID);
    check_value(HKEY_CLASSES_ROOT, L"Windows.IsoFile\\shell\\mount", L"CommandStateSync", L"");
    check_value(HKEY_CLASSES_ROOT, L"Windows.IsoFile\\shell\\mount", L"MultiSelectModel", L"Document");
    check_value(HKEY_CLASSES_ROOT, L"Windows.IsoFile\\shell\\mount\\command", L"DelegateExecute", MOUNT_CLSID);
    check_value(HKEY_CLASSES_ROOT, L"Windows.IsoFile\\shell\\mount\\command", NULL, L"%SystemRoot%\\Explorer.exe");
}
