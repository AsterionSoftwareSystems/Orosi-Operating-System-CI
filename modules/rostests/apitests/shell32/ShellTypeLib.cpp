/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     The Shell Controls And Automation type library stays registered for both platforms
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "shelltest.h"
#include <strsafe.h>

#define SHELL_TYPELIB L"TypeLib\\{50A7E9B0-70EF-11D1-B75A-00A0C90564FE}"

typedef HRESULT (WINAPI *PDLLREGISTERSERVER)(void);

/* The path a platform entry of version 1.0 names, expanded; FALSE when the entry is missing */
static BOOL
GetTypeLibPath(PCWSTR Platform, PWSTR Path, DWORD Chars)
{
    WCHAR Key[128], Raw[MAX_PATH];
    DWORD Size = sizeof(Raw);

    StringCchPrintfW(Key, _countof(Key), L"%s\\1.0\\0\\%s", SHELL_TYPELIB, Platform);
    if (RegGetValueW(HKEY_CLASSES_ROOT, Key, NULL, RRF_RT_REG_SZ | RRF_NOEXPAND | RRF_SUBKEY_WOW6464KEY, NULL,
                     Raw, &Size) != ERROR_SUCCESS &&
        RegGetValueW(HKEY_CLASSES_ROOT, Key, NULL, RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND | RRF_SUBKEY_WOW6464KEY, NULL,
                     Raw, &Size) != ERROR_SUCCESS)
    {
        return FALSE;
    }
    return ExpandEnvironmentStringsW(Raw, Path, Chars) != 0;
}

/* A 32-bit process builds its proxies for IShellDispatch and IShellFolderViewDual from the win32
   entry, a 64-bit one from win64; shell32 registering itself must keep the other platform's entry */
static void
CheckBothPlatforms(PCSTR When, PCWSTR Wow64Dir, PCWSTR SystemDir)
{
    WCHAR Path[MAX_PATH], Expected[MAX_PATH];
    HKEY hKey;

    StringCchPrintfW(Expected, _countof(Expected), L"%s\\shell32.dll", Wow64Dir);
    ok(GetTypeLibPath(L"win32", Path, _countof(Path)), "%s: version 1.0 has no win32 entry\n", When);
    ok(!_wcsicmp(Path, Expected), "%s: win32 entry is %S, expected %S\n", When, Path, Expected);

    StringCchPrintfW(Expected, _countof(Expected), L"%s\\shell32.dll", SystemDir);
    ok(GetTypeLibPath(L"win64", Path, _countof(Path)), "%s: version 1.0 has no win64 entry\n", When);
    ok(!_wcsicmp(Path, Expected), "%s: win64 entry is %S, expected %S\n", When, Path, Expected);

    /* Windows registers this library as version 1.0 only */
    hKey = NULL;
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, SHELL_TYPELIB L"\\1.1", 0, KEY_READ | KEY_WOW64_64KEY, &hKey) == ERROR_SUCCESS)
    {
        ok(FALSE, "%s: a version 1.1 key is registered\n", When);
        RegCloseKey(hKey);
    }
}

START_TEST(ShellTypeLib)
{
    WCHAR Wow64Dir[MAX_PATH], SystemDir[MAX_PATH];
    PDLLREGISTERSERVER pDllRegisterServer;
    HMODULE hShell32;
    HKEY hKey;
    HRESULT hr;

    if (!GetSystemWow64DirectoryW(Wow64Dir, _countof(Wow64Dir)) || sizeof(void *) != 8)
    {
        skip("not a 64-bit system with a WOW64 layer\n");
        return;
    }
    GetSystemDirectoryW(SystemDir, _countof(SystemDir));

    CheckBothPlatforms("as installed", Wow64Dir, SystemDir);

    /* Re-registering shell32 needs write access to HKCR; a non-administrator skips it */
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, SHELL_TYPELIB, 0, KEY_WRITE | KEY_WOW64_64KEY, &hKey) != ERROR_SUCCESS)
    {
        skip("HKCR is not writable here; shell32 is not registered again\n");
        return;
    }
    RegCloseKey(hKey);

    hShell32 = GetModuleHandleW(L"shell32.dll");
    pDllRegisterServer = (PDLLREGISTERSERVER)GetProcAddress(hShell32, "DllRegisterServer");
    ok(pDllRegisterServer != NULL, "shell32 exports no DllRegisterServer\n");
    if (!pDllRegisterServer)
        return;
    hr = pDllRegisterServer();
    ok(hr == S_OK, "DllRegisterServer returned 0x%lx\n", hr);
    CheckBothPlatforms("after DllRegisterServer", Wow64Dir, SystemDir);
}
