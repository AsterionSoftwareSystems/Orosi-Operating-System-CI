/*
 * PROJECT:     fontext_apitest
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests for DllRegisterServer of fontext.dll
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include <windows.h>
#include <sddl.h>
#include "wine/test.h"

typedef HRESULT (WINAPI *PFN_REGISTER)(void);

static DWORD ReadIni(PCWSTR Path, char* Buffer, DWORD Size)
{
    DWORD Read = 0;
    HANDLE hFile = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "desktop.ini: error %lu\n", GetLastError());
    if (hFile == INVALID_HANDLE_VALUE)
        return 0;
    ok(ReadFile(hFile, Buffer, Size, &Read, NULL), "ReadFile: error %lu\n", GetLastError());
    CloseHandle(hFile);
    return Read;
}

static BOOL CanWrite(PCWSTR Path)
{
    HANDLE hFile = CreateFileW(Path, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;
    CloseHandle(hFile);
    return TRUE;
}

static BOOL HasRequiredAttributes(PCWSTR Path)
{
    const DWORD Required = FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM;
    DWORD Attributes = GetFileAttributesW(Path);
    return Attributes != INVALID_FILE_ATTRIBUTES && (Attributes & Required) == Required;
}

static void TestAttributes(PFN_REGISTER pRegister, PCWSTR Path)
{
    if (!SetFileAttributesW(Path, FILE_ATTRIBUTE_NORMAL))
    {
        skip("The attributes cannot be changed: error %lu\n", GetLastError());
        return;
    }
    ok(!HasRequiredAttributes(Path), "attributes are still set\n");
    HRESULT hr = pRegister();
    ok(hr == S_OK, "DllRegisterServer without the attributes: 0x%08lx\n", hr);
    ok(HasRequiredAttributes(Path), "attributes 0x%lx\n", GetFileAttributesW(Path));
}

static void TestReadOnlyRights(PFN_REGISTER pRegister, PCWSTR Path)
{
    BYTE Saved[1024];
    DWORD Needed;
    PSECURITY_DESCRIPTOR pReadOnly = NULL;
    BOOL Changed = FALSE;
    WCHAR Volume[MAX_PATH];
    DWORD Flags = 0;

    if (!GetVolumePathNameW(Path, Volume, _countof(Volume)) ||
        !GetVolumeInformationW(Volume, NULL, 0, NULL, NULL, &Flags, NULL, 0) ||
        !(Flags & FILE_PERSISTENT_ACLS))
    {
        skip("The volume has no access rights\n");
        return;
    }

    if (CanWrite(Path))
    {
        if (!GetFileSecurityW(Path, DACL_SECURITY_INFORMATION, Saved, sizeof(Saved), &Needed) ||
            !ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;0x1200a9;;;WD)", SDDL_REVISION_1,
                                                                  &pReadOnly, NULL))
        {
            skip("No read-only security descriptor: error %lu\n", GetLastError());
            return;
        }
        Changed = SetFileSecurityW(Path, DACL_SECURITY_INFORMATION, pReadOnly);
        ok(Changed, "SetFileSecurityW: error %lu\n", GetLastError());
        LocalFree(pReadOnly);
    }

    ok(!CanWrite(Path), "desktop.ini is still writable\n");
    HRESULT hr = pRegister();
    ok(hr == S_OK, "DllRegisterServer without write access: 0x%08lx\n", hr);

    if (Changed)
        ok(SetFileSecurityW(Path, DACL_SECURITY_INFORMATION, Saved), "Restore: error %lu\n", GetLastError());
}

START_TEST(SelfRegister)
{
    char Before[512], After[512];
    WCHAR Path[MAX_PATH];

    HMODULE hModule = LoadLibraryW(L"fontext.dll");
    ok(hModule != NULL, "fontext.dll: error %lu\n", GetLastError());
    if (!hModule)
        return;

    PFN_REGISTER pRegister = (PFN_REGISTER)GetProcAddress(hModule, "DllRegisterServer");
    if (!pRegister)
    {
        skip("fontext.dll has no DllRegisterServer\n");
        FreeLibrary(hModule);
        return;
    }

    HRESULT hr = pRegister();
    if (hr == HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED) || hr == E_ACCESSDENIED)
    {
        HKEY hKey;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Classes\\CLSID", 0, KEY_CREATE_SUB_KEY, &hKey))
        {
            skip("Needs administrator rights\n");
            FreeLibrary(hModule);
            return;
        }
        RegCloseKey(hKey);
    }
    ok(hr == S_OK, "DllRegisterServer: 0x%08lx\n", hr);

    ExpandEnvironmentStringsW(L"%SystemRoot%\\Fonts\\desktop.ini", Path, _countof(Path));
    DWORD cbBefore = ReadIni(Path, Before, sizeof(Before));
    ok(cbBefore != 0, "desktop.ini is empty\n");

    TestAttributes(pRegister, Path);
    TestReadOnlyRights(pRegister, Path);

    DWORD cbAfter = ReadIni(Path, After, sizeof(After));
    ok(cbAfter == cbBefore && !memcmp(Before, After, cbBefore), "desktop.ini changed\n");
    ok(HasRequiredAttributes(Path), "attributes 0x%lx\n", GetFileAttributesW(Path));

    FreeLibrary(hModule);
}
