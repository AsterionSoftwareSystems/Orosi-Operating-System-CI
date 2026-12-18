/*
 * PROJECT:     ReactOS Application compatibility module
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Query registered compatibility databases for a process match
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "ntndk.h"
#include "strsafe.h"
#include "apphelp.h"

#include <winreg.h>

#define MATCH_CUSTOM_HKLM L"Software\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\Custom"
#define MATCH_INSTALLEDSDB_HKLM L"Software\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\InstalledSDB"
#define MATCH_CUSTOM_HKCU L"Software\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\Custom"
#define MATCH_INSTALLEDSDB_HKCU L"Software\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\InstalledSDB"

#define MATCH_CACHE_ENTRIES 16
#define MATCH_GUID_TEXT_LEN 39

typedef struct _MATCH_CACHE_ENTRY
{
    WCHAR ImagePath[MAX_PATH];
    BOOL Applies;
    BOOL SkipsPerUser;
} MATCH_CACHE_ENTRY, *PMATCH_CACHE_ENTRY;

static MATCH_CACHE_ENTRY MatchCache[MATCH_CACHE_ENTRIES];
static ULONG MatchCacheNext;

static
PCWSTR
MatchBaseName(
    PCWSTR ImagePath)
{
    PCWSTR p = ImagePath + wcslen(ImagePath);

    while (p > ImagePath && p[-1] != L'\\' && p[-1] != L'/')
        p--;
    return p;
}

static
BOOL
MatchTokenExcludesPerUserDbs(
    HANDLE Token)
{
    TOKEN_ELEVATION elevation;
    DWORD length;

    if (!GetTokenInformation(Token, TokenElevation, &elevation, sizeof(elevation), &length))
        return TRUE;
    return elevation.TokenIsElevated != 0;
}

/* Enumerate the database GUIDs registered for an exe name under one Custom
   root. For each GUID, resolve the database path and let the callback decide. */
static
BOOL
MatchEnumerateDatabases(
    HKEY CustomRoot,
    HKEY InstalledRoot,
    PCWSTR ImagePath,
    PCWSTR BaseName,
    BOOL SkipsPerUser,
    BOOL PerUserDb)
{
    HKEY exeKey = NULL;
    HKEY dbKey = NULL;
    WCHAR guidText[MATCH_GUID_TEXT_LEN];
    WCHAR valueName[MATCH_GUID_TEXT_LEN];
    DWORD valueLength;
    WCHAR databasePath[MAX_PATH];
    DWORD pathLength;
    DWORD type;
    LONG status;
    DWORD index;
    BOOL matched = FALSE;

    /* The registration writes Custom\<exename> with one value per database,
       the value name being the database GUID. */
    status = RegOpenKeyExW(CustomRoot, BaseName, 0, KEY_READ, &exeKey);
    if (status != ERROR_SUCCESS)
        return FALSE;

    for (index = 0; !matched; index++)
    {
        valueLength = RTL_NUMBER_OF(valueName);
        status = RegEnumValueW(exeKey, index, valueName, &valueLength, NULL, &type, NULL, NULL);
        if (status != ERROR_SUCCESS)
            break;

        /* A GUID value names a database under InstalledSDB\{guid}. */
        if (valueLength != MATCH_GUID_TEXT_LEN - 1)
            continue;

        StringCchCopyW(guidText, RTL_NUMBER_OF(guidText), valueName);

        status = RegOpenKeyExW(InstalledRoot, guidText, 0, KEY_READ, &dbKey);
        if (status != ERROR_SUCCESS)
            continue;

        pathLength = sizeof(databasePath);
        status = RegQueryValueExW(dbKey, L"DatabasePath", NULL, &type, (PBYTE)databasePath, &pathLength);
        RegCloseKey(dbKey);
        dbKey = NULL;
        if (status != ERROR_SUCCESS || type != REG_SZ ||
            pathLength < sizeof(WCHAR) || pathLength > sizeof(databasePath) ||
            (pathLength % sizeof(WCHAR)) != 0)
            continue;
        databasePath[RTL_NUMBER_OF(databasePath) - 1] = UNICODE_NULL;

        /* Per-user databases never apply to excluded tokens. */
        if (PerUserDb && SkipsPerUser)
            continue;

        {
            HSDB hsdb = SdbInitDatabase(0, databasePath);
            if (hsdb != NULL)
            {
                SDBQUERYRESULT result;

                RtlZeroMemory(&result, sizeof(result));
                if (SdbGetMatchingExe(hsdb, ImagePath, BaseName, NULL,
                                      SDBGMEF_IGNORE_ENVIRONMENT, &result))
                {
                    matched = TRUE;
                }
                SdbReleaseDatabase(hsdb);
            }
        }
    }

    RegCloseKey(exeKey);
    return matched;
}

/*
 * Decide whether any registered compatibility database matches ImagePath for
 * the process running as Token. Machine-scope databases (registered under
 * HKLM) apply to any process; per-user databases (registered under HKCU) apply
 * only when the token is not elevated. The result is cached per process.
 */
DWORD
WINAPI
ApphelpQueryRegisteredMatchEx(
    _In_ PCWSTR ImagePath,
    _In_ HANDLE Token,
    _Out_ PBOOL Applies)
{
    PCWSTR baseName;
    HANDLE processToken = NULL;
    ULONG i;
    BOOL applies = FALSE;
    BOOL skipsPerUser;

    if (!ImagePath || !Applies)
        return ERROR_INVALID_PARAMETER;
    *Applies = FALSE;

    if (Token == NULL)
    {
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &processToken))
            return GetLastError();
        Token = processToken;
    }

    skipsPerUser = MatchTokenExcludesPerUserDbs(Token);

    /* cache lookup */
    for (i = 0; i < MATCH_CACHE_ENTRIES; i++)
    {
        if (MatchCache[i].ImagePath[0] != UNICODE_NULL &&
            _wcsicmp(MatchCache[i].ImagePath, ImagePath) == 0 &&
            MatchCache[i].SkipsPerUser == skipsPerUser)
        {
            *Applies = MatchCache[i].Applies;
            if (processToken)
                CloseHandle(processToken);
            return ERROR_SUCCESS;
        }
    }

    baseName = MatchBaseName(ImagePath);

    if (!applies)
        applies = MatchEnumerateDatabases(HKEY_LOCAL_MACHINE, HKEY_LOCAL_MACHINE,
                                          ImagePath, baseName, skipsPerUser, FALSE);
    if (!applies)
        applies = MatchEnumerateDatabases(HKEY_CURRENT_USER, HKEY_CURRENT_USER,
                                          ImagePath, baseName, skipsPerUser, TRUE);

    /* cache store (round-robin) */
    StringCchCopyW(MatchCache[MatchCacheNext].ImagePath,
                   RTL_NUMBER_OF(MatchCache[MatchCacheNext].ImagePath), ImagePath);
    MatchCache[MatchCacheNext].Applies = applies;
    MatchCache[MatchCacheNext].SkipsPerUser = skipsPerUser;
    MatchCacheNext = (MatchCacheNext + 1) % MATCH_CACHE_ENTRIES;

    if (processToken)
        CloseHandle(processToken);
    *Applies = applies;
    return ERROR_SUCCESS;
}

DWORD
WINAPI
ApphelpQueryRegisteredMatch(
    _In_ PCWSTR ImagePath,
    _Out_ PBOOL Applies)
{
    return ApphelpQueryRegisteredMatchEx(ImagePath, NULL, Applies);
}

/* Enumerate the installed databases under one root and append them to the
   HSDB. GUID names are sorted first: the TAGREF database index encodes the
   position, and the child process that later unpacks the query result must
   open the databases in exactly the same order. */
static
BOOL
MatchAddInstalledDatabases(
    HSDB hsdb,
    HKEY InstalledRoot,
    BOOL SkipsPerUser,
    BOOL PerUserDb)
{
    WCHAR guids[SDB_MAX_SDBS][MATCH_GUID_TEXT_LEN];
    ULONG count = 0, i, j;
    DWORD index, length;
    WCHAR databasePath[MAX_PATH];
    DWORD pathLength;
    DWORD type;
    HKEY dbKey;
    LONG status;

    for (index = 0; count < SDB_MAX_SDBS - 1; index++)
    {
        length = MATCH_GUID_TEXT_LEN;
        status = RegEnumKeyExW(InstalledRoot, index, guids[count], &length,
                               NULL, NULL, NULL, NULL);
        if (status != ERROR_SUCCESS)
            break;
        if (length == MATCH_GUID_TEXT_LEN - 1)
            count++;
    }

    /* insertion sort on the GUID text for a deterministic order */
    for (i = 1; i < count; i++)
    {
        WCHAR tmp[MATCH_GUID_TEXT_LEN];

        StringCchCopyW(tmp, RTL_NUMBER_OF(tmp), guids[i]);
        for (j = i; j > 0 && wcscmp(guids[j - 1], tmp) > 0; j--)
            StringCchCopyW(guids[j], RTL_NUMBER_OF(guids[j]), guids[j - 1]);
        StringCchCopyW(guids[j], RTL_NUMBER_OF(guids[j]), tmp);
    }

    for (i = 0; i < count; i++)
    {
        if (PerUserDb && SkipsPerUser)
            break;

        status = RegOpenKeyExW(InstalledRoot, guids[i], 0, KEY_READ, &dbKey);
        if (status != ERROR_SUCCESS)
            continue;
        pathLength = sizeof(databasePath);
        status = RegQueryValueExW(dbKey, L"DatabasePath", NULL, &type,
                                  (PBYTE)databasePath, &pathLength);
        RegCloseKey(dbKey);
        if (status != ERROR_SUCCESS || type != REG_SZ ||
            pathLength < sizeof(WCHAR) || pathLength > sizeof(databasePath) ||
            (pathLength % sizeof(WCHAR)) != 0)
            continue;
        databasePath[RTL_NUMBER_OF(databasePath) - 1] = UNICODE_NULL;

        SdbpAddDatabaseFile(hsdb, databasePath);
    }
    return TRUE;
}

/* Open an HSDB over the main shim database plus every registered database.
   Per-user (HKCU) databases are included only for a non-elevated token. */
HSDB
SdbpOpenRegisteredShimDatabases(HANDLE Token)
{
    HSDB hsdb = SdbInitDatabase(HID_DOS_PATHS | SDB_DATABASE_MAIN_SHIM, NULL);
    HKEY key;
    BOOL skipsPerUser = MatchTokenExcludesPerUserDbs(Token);

    if (!hsdb)
        return NULL;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, MATCH_INSTALLEDSDB_HKLM, 0,
                      KEY_READ, &key) == ERROR_SUCCESS)
    {
        MatchAddInstalledDatabases(hsdb, key, skipsPerUser, FALSE);
        RegCloseKey(key);
    }
    if (RegOpenKeyExW(HKEY_CURRENT_USER, MATCH_INSTALLEDSDB_HKCU, 0,
                      KEY_READ, &key) == ERROR_SUCCESS)
    {
        MatchAddInstalledDatabases(hsdb, key, skipsPerUser, TRUE);
        RegCloseKey(key);
    }
    return hsdb;
}
