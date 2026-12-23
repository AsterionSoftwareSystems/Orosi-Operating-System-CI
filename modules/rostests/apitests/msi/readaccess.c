/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     A caller without write access finds the products and patches of the machine
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>
#include <winreg.h>
#include <msi.h>

#define PRODUCT_CODE L"{6B1F2D3C-4E5A-4B6C-8D7E-0F1A2B3C4D5E}"
#define PRODUCT_KEY  L"Software\\Classes\\Installer\\Products\\C3D2F1B6A5E4C6B4D8E7F0A1B2C3D4E5"

#define PATCHED_CODE L"{6B1F2D3C-4E5A-4B6C-8D7E-0F1A2B3C4D5F}"
#define PATCHED_KEY  L"Software\\Classes\\Installer\\Products\\C3D2F1B6A5E4C6B4D8E7F0A1B2C3D4F5"
#define PATCHED_DATA L"Software\\Microsoft\\Windows\\CurrentVersion\\Installer\\UserData\\S-1-5-18\\Products\\" \
                     L"C3D2F1B6A5E4C6B4D8E7F0A1B2C3D4F5"
#define PATCH_CODE   L"{6B1F2D3C-4E5A-4B6C-8D7E-0F1A2B3C4D60}"
#define PATCH_NAME   L"C3D2F1B6A5E4C6B4D8E7F0A1B2C3D406"
#define TRANSFORMS   L":Fixture;:#Fixture"

static HANDLE create_limited_token(void)
{
    BYTE admins[SECURITY_MAX_SID_SIZE];
    DWORD size = sizeof(admins);
    SID_AND_ATTRIBUTES disabled;
    HANDLE token, limited = NULL, thread_token = NULL;

    if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, admins, &size))
        return NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &token))
        return NULL;
    disabled.Sid = admins;
    disabled.Attributes = 0;
    if (CreateRestrictedToken(token, DISABLE_MAX_PRIVILEGE, 1, &disabled, 0, NULL, 0, NULL, &limited))
    {
        DuplicateTokenEx(limited, TOKEN_IMPERSONATE | TOKEN_QUERY, NULL, SecurityImpersonation, TokenImpersonation,
                         &thread_token);
        CloseHandle(limited);
    }
    CloseHandle(token);
    return thread_token;
}

static void check_product(const char *who)
{
    WCHAR value[64];
    DWORD length;
    UINT r;

    length = ARRAYSIZE(value);
    value[0] = 0;
    r = MsiGetProductInfoExW(PRODUCT_CODE, NULL, MSIINSTALLCONTEXT_MACHINE, L"ProductName", value, &length);
    ok(r == ERROR_SUCCESS, "%s: ProductName: %u\n", who, r);
    ok(!wcscmp(value, L"Read Access Fixture"), "%s: ProductName is '%ls'\n", who, value);

    length = ARRAYSIZE(value);
    value[0] = 0;
    r = MsiGetProductInfoExW(PRODUCT_CODE, NULL, MSIINSTALLCONTEXT_MACHINE, L"State", value, &length);
    ok(r == ERROR_SUCCESS, "%s: State: %u\n", who, r);
    ok(!wcscmp(value, L"1"), "%s: State is '%ls'\n", who, value);
}

static void check_patch(const char *who)
{
    WCHAR value[64];
    DWORD length = ARRAYSIZE(value);
    UINT r;

    value[0] = 0;
    r = MsiGetPatchInfoExW(PATCH_CODE, PATCHED_CODE, NULL, MSIINSTALLCONTEXT_MACHINE, L"Transforms", value, &length);
    ok(r == ERROR_SUCCESS, "%s: Transforms: %u\n", who, r);
    ok(!wcscmp(value, TRANSFORMS), "%s: Transforms is '%ls'\n", who, value);
}

static LONG create_machine_key(const WCHAR *path, const WCHAR *name, const WCHAR *value)
{
    HKEY key;
    LONG r;

    r = RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_WRITE | KEY_WOW64_64KEY, NULL, &key, NULL);
    if (r != ERROR_SUCCESS)
        return r;
    if (name)
        r = RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)value, (lstrlenW(value) + 1) * sizeof(WCHAR));
    RegCloseKey(key);
    return r;
}

static void delete_machine_key(const WCHAR *path)
{
    LONG r = RegDeleteKeyExW(HKEY_LOCAL_MACHINE, path, KEY_WOW64_64KEY, 0);

    ok(r == ERROR_SUCCESS, "cleanup of %ls: %ld\n", path, r);
}

START_TEST(readaccess)
{
    HANDLE limited;
    HKEY probe;
    LONG r;

    r = create_machine_key(PRODUCT_KEY, L"ProductName", L"Read Access Fixture");
    if (r != ERROR_SUCCESS)
    {
        skip("no write access to the machine's products: %ld\n", r);
        return;
    }
    r = create_machine_key(PATCHED_KEY L"\\Patches", PATCH_NAME, TRANSFORMS);
    ok(r == ERROR_SUCCESS, "Patches of the product: %ld\n", r);
    r = create_machine_key(PATCHED_DATA L"\\InstallProperties", NULL, NULL);
    ok(r == ERROR_SUCCESS, "InstallProperties: %ld\n", r);
    r = create_machine_key(PATCHED_DATA L"\\Patches\\" PATCH_NAME, NULL, NULL);
    ok(r == ERROR_SUCCESS, "Patches of the product data: %ld\n", r);

    check_product("full token");
    check_patch("full token");

    limited = create_limited_token();
    ok(limited != NULL, "no limited token: %lu\n", GetLastError());
    if (limited && SetThreadToken(NULL, limited))
    {
        r = RegOpenKeyExW(HKEY_LOCAL_MACHINE, PRODUCT_KEY, 0, KEY_ALL_ACCESS | KEY_WOW64_64KEY, &probe);
        ok(r == ERROR_ACCESS_DENIED, "the limited token opens the key with full access: %ld\n", r);
        if (r == ERROR_SUCCESS)
            RegCloseKey(probe);
        check_product("limited token");
        check_patch("limited token");
        RevertToSelf();
    }
    if (limited)
        CloseHandle(limited);

    delete_machine_key(PRODUCT_KEY);
    delete_machine_key(PATCHED_KEY L"\\Patches");
    delete_machine_key(PATCHED_KEY);
    delete_machine_key(PATCHED_DATA L"\\Patches\\" PATCH_NAME);
    delete_machine_key(PATCHED_DATA L"\\Patches");
    delete_machine_key(PATCHED_DATA L"\\InstallProperties");
    delete_machine_key(PATCHED_DATA);
}
