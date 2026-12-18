/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Test the registered-database compatibility match query
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <windows.h>
#ifdef __REACTOS__
#include <ntndk.h>
#else
#include <winternl.h>
#endif
#include <strsafe.h>
#include <stdio.h>

#include "wine/test.h"

#include "apphelp_apitest.h"

static const GUID GUID_DATABASE_REGMATCH = { 0xe39b0eb0, 0x55db, 0x450b, { 0x9b, 0xd4, 0xd2, 0x0c, 0x94, 0x84, 0x26, 0x0f } };
/* Invented per-user database identity, written by this test on both sides of
   the registry contract (InstalledSDB key name and Custom value name). */
static const WCHAR GUID_TEXT_PERUSER[] = L"{01234567-89ab-cdef-0123-456789abcdef}";

#define APPCOMPAT_INSTALLEDSDB L"Software\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\InstalledSDB"
#define APPCOMPAT_CUSTOM L"Software\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\Custom"

static DWORD (WINAPI *pApphelpQueryRegisteredMatch)(PCWSTR ImagePath, PBOOL Applies);
static DWORD (WINAPI *pApphelpQueryRegisteredMatchEx)(PCWSTR ImagePath, HANDLE Token, PBOOL Applies);
static BOOL (WINAPI *pSdbRegisterDatabase)(LPCWSTR pszDatabasePath, DWORD dwDatabaseType);
static BOOL (WINAPI *pSdbUnregisterDatabase)(REFGUID pguidDB);

static
BOOL
TestCurrentTokenElevated(VOID)
{
    HANDLE token;
    TOKEN_ELEVATION elevation;
    DWORD length;
    BOOL elevated = FALSE;

    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
    {
        if (GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &length))
            elevated = elevation.TokenIsElevated != 0;
        CloseHandle(token);
    }
    return elevated;
}

/* Return the GUID text of the InstalledSDB entry whose DatabasePath equals
   DatabasePath, so the test references the database the same way the
   registration wrote it. */
static
BOOL
FindInstalledDbGuid(HKEY Root, PCWSTR DatabasePath, WCHAR* GuidText, ULONG GuidTextChars)
{
    HKEY key, dbKey;
    WCHAR name[64];
    DWORD nameLength, index;
    WCHAR storedPath[MAX_PATH * 2];
    DWORD storedLength;
    LONG status;

    status = RegOpenKeyExW(Root, APPCOMPAT_INSTALLEDSDB, 0, KEY_READ, &key);
    if (status != ERROR_SUCCESS)
        return FALSE;

    for (index = 0; ; index++)
    {
        nameLength = RTL_NUMBER_OF(name);
        status = RegEnumKeyExW(key, index, name, &nameLength, NULL, NULL, NULL, NULL);
        if (status != ERROR_SUCCESS)
            break;
        status = RegOpenKeyExW(key, name, 0, KEY_READ, &dbKey);
        if (status != ERROR_SUCCESS)
            continue;
        storedLength = sizeof(storedPath);
        status = RegQueryValueExW(dbKey, L"DatabasePath", NULL, NULL, (PBYTE)storedPath, &storedLength);
        RegCloseKey(dbKey);
        if (status == ERROR_SUCCESS && !wcscmp(storedPath, DatabasePath))
        {
            StringCchCopyW(GuidText, GuidTextChars, name);
            RegCloseKey(key);
            return TRUE;
        }
    }
    RegCloseKey(key);
    return FALSE;
}

/* Register one database GUID for an exe name under a Custom root. The
   registration shape mirrors sdbinst: one value per database, the value
   name being the database GUID. */
static
VOID
AddCustomDbRef(HKEY Root, PCWSTR ExeName, PCWSTR GuidText)
{
    WCHAR path[MAX_PATH];
    HKEY key;
    DWORD one = 1;

    StringCchPrintfW(path, RTL_NUMBER_OF(path), L"%s\\%s", APPCOMPAT_CUSTOM, ExeName);
    if (RegCreateKeyExW(Root, path, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL) == ERROR_SUCCESS)
    {
        RegSetValueExW(key, GuidText, 0, REG_DWORD, (const BYTE*)&one, sizeof(one));
        RegCloseKey(key);
    }
}

static
VOID
RemoveCustomDbRef(HKEY Root, PCWSTR ExeName)
{
    WCHAR path[MAX_PATH];
    HKEY key;

    StringCchPrintfW(path, RTL_NUMBER_OF(path), L"%s\\%s", APPCOMPAT_CUSTOM, ExeName);
    if (RegOpenKeyExW(Root, path, 0, KEY_SET_VALUE | KEY_QUERY_VALUE, &key) == ERROR_SUCCESS)
    {
        WCHAR valueName[64];
        DWORD valueNameLength;

        for (;;)
        {
            valueNameLength = RTL_NUMBER_OF(valueName);
            if (RegEnumValueW(key, 0, valueName, &valueNameLength, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
                break;
            RegDeleteValueW(key, valueName);
        }
        RegCloseKey(key);
    }
    RegDeleteKeyW(Root, path);
}

static
VOID
WritePerUserInstalledDb(PCWSTR GuidText, PCWSTR DatabasePath)
{
    WCHAR path[MAX_PATH];
    HKEY key;

    StringCchPrintfW(path, RTL_NUMBER_OF(path), L"%s\\%s", APPCOMPAT_INSTALLEDSDB, GuidText);
    if (RegCreateKeyExW(HKEY_CURRENT_USER, path, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL) == ERROR_SUCCESS)
    {
        RegSetValueExW(key, L"DatabasePath", 0, REG_SZ, (const BYTE*)DatabasePath, (lstrlenW(DatabasePath) + 1) * sizeof(WCHAR));
        RegCloseKey(key);
    }
}

static
VOID
DeletePerUserInstalledDb(PCWSTR GuidText)
{
    WCHAR path[MAX_PATH];

    StringCchPrintfW(path, RTL_NUMBER_OF(path), L"%s\\%s", APPCOMPAT_INSTALLEDSDB, GuidText);
    RegDeleteKeyW(HKEY_CURRENT_USER, path);
}

static
VOID
QueryAndExpect(PCWSTR ImagePath, BOOL ExpectedApplies, const char* What)
{
    BOOL applies = !ExpectedApplies;
    DWORD error = pApphelpQueryRegisteredMatch(ImagePath, &applies);

    ok(error == ERROR_SUCCESS, "%s: expected ERROR_SUCCESS, got %lu\n", What, error);
    ok(applies == ExpectedApplies, "%s: expected applies %d, got %d\n", What, ExpectedApplies, applies);
}

START_TEST(regmatch)
{
    HMODULE hdll;
    WCHAR workdir[MAX_PATH], exepath[MAX_PATH];
    WCHAR dbpath[MAX_PATH * 2];
    WCHAR guidText[64];
    DWORD length;
    BOOL elevated;

    silence_debug_output();
    hdll = LoadLibraryA("apphelp.dll");

    *(void**)&pApphelpQueryRegisteredMatch = (void*)GetProcAddress(hdll, "ApphelpQueryRegisteredMatch");
    *(void**)&pApphelpQueryRegisteredMatchEx = (void*)GetProcAddress(hdll, "ApphelpQueryRegisteredMatchEx");
    *(void**)&pSdbRegisterDatabase = (void*)GetProcAddress(hdll, "SdbRegisterDatabase");
    *(void**)&pSdbUnregisterDatabase = (void*)GetProcAddress(hdll, "SdbUnregisterDatabase");

    if (!pApphelpQueryRegisteredMatch || !pApphelpQueryRegisteredMatchEx ||
        !pSdbRegisterDatabase || !pSdbUnregisterDatabase)
    {
        skip("Not all functions present: %p, %p, %p, %p\n",
             pApphelpQueryRegisteredMatch, pApphelpQueryRegisteredMatchEx,
             pSdbRegisterDatabase, pSdbUnregisterDatabase);
        return;
    }

    if (!IsUserAdmin())
    {
        skip("Not running as admin, unable to install databases!\n");
        return;
    }

    g_WinVersion = get_module_version(hdll);

    length = GetTempPathW(_countof(workdir), workdir);
    ok(length != 0, "GetTempPathW error: %lu\n", GetLastError());
    if (!length)
        return;
    StringCchCatW(workdir, _countof(workdir), L"apphelp_regmatch");
    CreateDirectoryW(workdir, NULL);

    /* Machine-scope database: registered under HKLM, referenced for one exe. */
    test_create_db(L"regmatch_db.sdb", g_WinVersion >= WINVER_WIN10);
    length = GetFullPathNameW(L"regmatch_db.sdb", _countof(dbpath), dbpath, NULL);
    ok(length != 0, "GetFullPathNameW error: %lu\n", GetLastError());

    if (pSdbRegisterDatabase(dbpath, 0))
    {
        if (FindInstalledDbGuid(HKEY_LOCAL_MACHINE, dbpath, guidText, RTL_NUMBER_OF(guidText)))
        {
            AddCustomDbRef(HKEY_LOCAL_MACHINE, L"test_match0.exe", guidText);
            StringCchPrintfW(exepath, _countof(exepath), L"%s\\test_match0.exe", workdir);
            test_create_exe(exepath, 0);
            QueryAndExpect(exepath, TRUE, "machine database registered for the exe");
            RemoveCustomDbRef(HKEY_LOCAL_MACHINE, L"test_match0.exe");
        }
        else
        {
            ok(0, "registration of %s not found under InstalledSDB\n", wine_dbgstr_w(dbpath));
        }
        ok_int(pSdbUnregisterDatabase(&GUID_DATABASE_REGMATCH), TRUE);
    }
    else
    {
        ok(0, "SdbRegisterDatabase failed for %s\n", wine_dbgstr_w(dbpath));
    }

    /* The same database matches this exe name, but no Custom entry names a
       database for it, so nothing applies. */
    StringCchPrintfW(exepath, _countof(exepath), L"%s\\test_match1.exe", workdir);
    test_create_exe(exepath, 0);
    QueryAndExpect(exepath, FALSE, "no Custom entry for the exe");

    /* Per-user database: applies only while the token is not elevated. */
    elevated = TestCurrentTokenElevated();
    WritePerUserInstalledDb(GUID_TEXT_PERUSER, dbpath);
    AddCustomDbRef(HKEY_CURRENT_USER, L"test_match2.exe", GUID_TEXT_PERUSER);
    StringCchPrintfW(exepath, _countof(exepath), L"%s\\test_match2.exe", workdir);
    test_create_exe(exepath, 0);
    QueryAndExpect(exepath, !elevated, "per-user database scope");
    RemoveCustomDbRef(HKEY_CURRENT_USER, L"test_match2.exe");
    DeletePerUserInstalledDb(GUID_TEXT_PERUSER);

    /* Parameter validation runs before the per-process result cache. */
    ok_int(pApphelpQueryRegisteredMatchEx(NULL, NULL, &elevated), ERROR_INVALID_PARAMETER);
    ok_int(pApphelpQueryRegisteredMatchEx(exepath, NULL, NULL), ERROR_INVALID_PARAMETER);

    DeleteFileW(L"regmatch_db.sdb");
    StringCchPrintfW(exepath, _countof(exepath), L"%s\\test_match0.exe", workdir);
    DeleteFileW(exepath);
    StringCchPrintfW(exepath, _countof(exepath), L"%s\\test_match1.exe", workdir);
    DeleteFileW(exepath);
    StringCchPrintfW(exepath, _countof(exepath), L"%s\\test_match2.exe", workdir);
    DeleteFileW(exepath);
    RemoveDirectoryW(workdir);
}
