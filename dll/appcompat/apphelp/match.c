/*
 * PROJECT:     LiberNT
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Compatibility database registration matching for the shim engine
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include "ntndk.h"
#include "strsafe.h"
#include "apphelp.h"

#include "winreg.h"

#define MATCH_CUSTOM_HKLM L"Software\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\Custom"
#define MATCH_INSTALLEDSDB_HKLM L"Software\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\InstalledSDB"

#define REGISTRY_MACHINE L"\\Registry\\Machine"

#define MATCH_CACHE_ENTRIES 16
#define MATCH_GUID_TEXT_LEN 39
#define MATCH_GUID_TEXT_CHARS (MATCH_GUID_TEXT_LEN - 1)

typedef struct _MATCH_CACHE_ENTRY
{
    WCHAR ImagePath[MAX_PATH];
    BOOL Applies;
    BOOL SkipsPerUser;
} MATCH_CACHE_ENTRY, *PMATCH_CACHE_ENTRY;

static MATCH_CACHE_ENTRY MatchCache[MATCH_CACHE_ENTRIES];
static ULONG MatchCacheNext;

/* The cache is shared by every thread of this process; a lookup must never
   see a new path with the old applies/scope fields, or the scope gate is
   bypassed under a race. One lock guards lookup and store. */
static RTL_SRWLOCK MatchCacheLock;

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

/* Whether per-user databases must be skipped for this token: an elevated
   token never applies them, and so does a token whose elevation cannot be
   determined. */
static
BOOL
MatchTokenExcludesPerUserDbs(
    HANDLE Token)
{
    TOKEN_ELEVATION elevation;
    HANDLE processToken = NULL;
    ULONG length;
    NTSTATUS status;

    if (Token == NULL)
    {
        status = NtOpenProcessToken(NtCurrentProcess(), TOKEN_QUERY, &processToken);
        if (!NT_SUCCESS(status))
            return TRUE;
        Token = processToken;
    }

    status = NtQueryInformationToken(Token, TokenElevation, &elevation, sizeof(elevation), &length);
    if (processToken)
        NtClose(processToken);

    if (!NT_SUCCESS(status))
        return TRUE;
    return elevation.TokenIsElevated != 0;
}

static ACCESS_MASK MatchQueryFlag = 0xffffffff;
static
ACCESS_MASK
MatchWow64QueryFlag(void)
{
    if (MatchQueryFlag == 0xffffffff)
    {
        ULONG_PTR wow64 = 0;
        NTSTATUS status = NtQueryInformationProcess(NtCurrentProcess(), ProcessWow64Information, &wow64, sizeof(wow64), NULL);
        MatchQueryFlag = (NT_SUCCESS(status) && wow64 != 0) ? KEY_WOW64_64KEY : 0;
    }
    return MatchQueryFlag;
}

/* Open one of the AppCompatFlags roots, machine or current user. */
static
HANDLE
MatchOpenRoot(
    BOOL Machine,
    PCWSTR SubPath,
    ACCESS_MASK Access)
{
    UNICODE_STRING basePath, fullPath;
    OBJECT_ATTRIBUTES attributes = RTL_INIT_OBJECT_ATTRIBUTES(&fullPath, OBJ_CASE_INSENSITIVE);
    HANDLE key = NULL;
    NTSTATUS status;

    if (Machine)
    {
        RtlInitUnicodeString(&basePath, REGISTRY_MACHINE);
    }
    else
    {
        status = RtlFormatCurrentUserKeyPath(&basePath);
        if (!NT_SUCCESS(status))
            return NULL;
    }

    RtlInitEmptyUnicodeString(&fullPath, NULL, 0);
    fullPath.MaximumLength = (USHORT)(basePath.Length + (SdbpStrlen(SubPath) + 1) * sizeof(WCHAR));
    fullPath.Buffer = SdbAlloc(fullPath.MaximumLength);
    if (!fullPath.Buffer)
    {
        if (!Machine)
            RtlFreeUnicodeString(&basePath);
        return NULL;
    }
    RtlAppendUnicodeStringToString(&fullPath, &basePath);
    if (!Machine)
        RtlFreeUnicodeString(&basePath);
    RtlAppendUnicodeToString(&fullPath, L"\\");
    RtlAppendUnicodeToString(&fullPath, SubPath);

    status = NtOpenKey(&key, Access | MatchWow64QueryFlag(), &attributes);

    SdbFree(fullPath.Buffer);
    if (!NT_SUCCESS(status))
        return NULL;
    return key;
}

/* Open a subkey by name relative to an open root. */
static
HANDLE
MatchOpenSubKey(
    HANDLE Root,
    PCWSTR Name,
    ACCESS_MASK Access)
{
    UNICODE_STRING subName;
    OBJECT_ATTRIBUTES attributes = RTL_INIT_OBJECT_ATTRIBUTES(&subName, OBJ_CASE_INSENSITIVE);
    HANDLE key = NULL;

    RtlInitUnicodeString(&subName, Name);
    attributes.RootDirectory = Root;
    if (!NT_SUCCESS(NtOpenKey(&key, Access | MatchWow64QueryFlag(), &attributes)))
        return NULL;
    return key;
}

/* Read a DatabasePath value with the untrusted-input rules: REG_SZ only,
   an even in-range length, and a forced terminator. */
static
BOOL
MatchReadDatabasePath(
    HANDLE DbKey,
    WCHAR *Path,
    ULONG PathChars)
{
    UNICODE_STRING valueName;
    struct
    {
        KEY_VALUE_PARTIAL_INFORMATION Info;
        WCHAR Data[MAX_PATH];
    } buffer;
    ULONG resultLength;

    RtlInitUnicodeString(&valueName, L"DatabasePath");
    if (!NT_SUCCESS(NtQueryValueKey(DbKey, &valueName, KeyValuePartialInformation,
                                    &buffer, sizeof(buffer), &resultLength)))
        return FALSE;

    if (buffer.Info.Type != REG_SZ ||
        buffer.Info.DataLength < sizeof(WCHAR) ||
        buffer.Info.DataLength > PathChars * sizeof(WCHAR) ||
        (buffer.Info.DataLength % sizeof(WCHAR)) != 0)
        return FALSE;

    RtlCopyMemory(Path, buffer.Info.Data, buffer.Info.DataLength);
    Path[PathChars - 1] = UNICODE_NULL;
    return TRUE;
}

/* Enumerate the database GUIDs registered for an exe name under one Custom
   root. For each GUID, resolve the database path and let the callback decide. */
static
BOOL
MatchEnumerateDatabases(
    BOOL Machine,
    PCWSTR ImagePath,
    PCWSTR BaseName,
    BOOL SkipsPerUser,
    BOOL PerUserDb)
{
    HANDLE customRoot = NULL, installedRoot = NULL, dbKey = NULL, exeKey = NULL;
    WCHAR databasePath[MAX_PATH];
    WCHAR guidText[MATCH_GUID_TEXT_LEN];
    struct
    {
        KEY_VALUE_BASIC_INFORMATION Info;
        WCHAR Name[MATCH_GUID_TEXT_CHARS];
    } valueInfo;
    ULONG index, resultLength;
    BOOL matched = FALSE;

    customRoot = MatchOpenRoot(Machine, MATCH_CUSTOM_HKLM, KEY_READ);
    if (!customRoot)
        return FALSE;
    installedRoot = MatchOpenRoot(Machine, MATCH_INSTALLEDSDB_HKLM, KEY_READ);
    if (!installedRoot)
    {
        NtClose(customRoot);
        return FALSE;
    }

    /* The registration writes Custom\<exename> with one value per database,
       the value name being the database GUID. */
    exeKey = MatchOpenSubKey(customRoot, BaseName, KEY_READ);
    if (!exeKey)
    {
        NtClose(installedRoot);
        NtClose(customRoot);
        return FALSE;
    }

    for (index = 0; !matched; index++)
    {
        NTSTATUS status;
        resultLength = 0;
        status = NtEnumerateValueKey(exeKey, index, KeyValueBasicInformation,
                                     &valueInfo, sizeof(valueInfo), &resultLength);
        if (status == STATUS_BUFFER_OVERFLOW || status == STATUS_BUFFER_TOO_SMALL)
            continue;
        if (!NT_SUCCESS(status))
            break;

        /* A GUID value names a database under InstalledSDB\{guid}. */
        if (valueInfo.Info.NameLength != MATCH_GUID_TEXT_CHARS * sizeof(WCHAR))
            continue;

        RtlCopyMemory(guidText, valueInfo.Info.Name, valueInfo.Info.NameLength);
        guidText[MATCH_GUID_TEXT_CHARS] = UNICODE_NULL;

        dbKey = MatchOpenSubKey(installedRoot, guidText, KEY_READ);
        if (!dbKey)
            continue;

        if (!MatchReadDatabasePath(dbKey, databasePath, RTL_NUMBER_OF(databasePath)))
        {
            NtClose(dbKey);
            dbKey = NULL;
            continue;
        }
        NtClose(dbKey);
        dbKey = NULL;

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

    NtClose(exeKey);
    NtClose(installedRoot);
    NtClose(customRoot);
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
    ULONG i;
    BOOL applies = FALSE;
    BOOL skipsPerUser;

    if (!ImagePath || !Applies)
        return ERROR_INVALID_PARAMETER;
    *Applies = FALSE;

    skipsPerUser = MatchTokenExcludesPerUserDbs(Token);

    /* cache lookup */
    RtlAcquireSRWLockExclusive(&MatchCacheLock);
    for (i = 0; i < MATCH_CACHE_ENTRIES; i++)
    {
        if (MatchCache[i].ImagePath[0] != UNICODE_NULL &&
            _wcsicmp(MatchCache[i].ImagePath, ImagePath) == 0 &&
            MatchCache[i].SkipsPerUser == skipsPerUser)
        {
            *Applies = MatchCache[i].Applies;
            RtlReleaseSRWLockExclusive(&MatchCacheLock);
            return ERROR_SUCCESS;
        }
    }

    baseName = MatchBaseName(ImagePath);

    if (!applies)
        applies = MatchEnumerateDatabases(TRUE, ImagePath, baseName, skipsPerUser, FALSE);
    if (!applies)
        applies = MatchEnumerateDatabases(FALSE, ImagePath, baseName, skipsPerUser, TRUE);

    /* cache store (round-robin) */
    StringCchCopyW(MatchCache[MatchCacheNext].ImagePath,
                   RTL_NUMBER_OF(MatchCache[MatchCacheNext].ImagePath), ImagePath);
    MatchCache[MatchCacheNext].Applies = applies;
    MatchCache[MatchCacheNext].SkipsPerUser = skipsPerUser;
    MatchCacheNext = (MatchCacheNext + 1) % MATCH_CACHE_ENTRIES;
    RtlReleaseSRWLockExclusive(&MatchCacheLock);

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
    BOOL Machine,
    BOOL SkipsPerUser,
    BOOL PerUserDb)
{
    WCHAR guids[SDB_MAX_SDBS][MATCH_GUID_TEXT_LEN];
    ULONG count = 0, i, j;
    DWORD index;
    WCHAR databasePath[MAX_PATH];
    HANDLE installedRoot = NULL, dbKey = NULL;
    struct
    {
        KEY_BASIC_INFORMATION Info;
        WCHAR Name[MATCH_GUID_TEXT_CHARS];
    } keyInfo;
    ULONG resultLength;

    installedRoot = MatchOpenRoot(Machine, MATCH_INSTALLEDSDB_HKLM, KEY_READ);
    if (!installedRoot)
        return FALSE;

    for (index = 0; count < SDB_MAX_SDBS - 1; index++)
    {
        NTSTATUS status;
        resultLength = 0;
        status = NtEnumerateKey(installedRoot, index, KeyBasicInformation,
                                &keyInfo, sizeof(keyInfo), &resultLength);
        if (status == STATUS_BUFFER_OVERFLOW || status == STATUS_BUFFER_TOO_SMALL)
            continue;
        if (!NT_SUCCESS(status))
            break;
        if (keyInfo.Info.NameLength == MATCH_GUID_TEXT_CHARS * sizeof(WCHAR))
        {
            RtlCopyMemory(guids[count], keyInfo.Info.Name, keyInfo.Info.NameLength);
            guids[count][MATCH_GUID_TEXT_CHARS] = UNICODE_NULL;
            count++;
        }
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

        dbKey = MatchOpenSubKey(installedRoot, guids[i], KEY_READ);
        if (!dbKey)
            continue;

        if (!MatchReadDatabasePath(dbKey, databasePath, RTL_NUMBER_OF(databasePath)))
        {
            NtClose(dbKey);
            dbKey = NULL;
            continue;
        }
        NtClose(dbKey);
        dbKey = NULL;

        SdbpAddDatabaseFile(hsdb, databasePath);
    }
    NtClose(installedRoot);
    return TRUE;
}

/* Open an HSDB over the main shim database plus every registered database.
   Per-user (HKCU) databases are included only for a token that does not
   exclude them (elevated, or of unknown elevation). */
HSDB
SdbpOpenRegisteredShimDatabases(HANDLE Token)
{
    HSDB hsdb = SdbInitDatabase(HID_DOS_PATHS | SDB_DATABASE_MAIN_SHIM, NULL);
    BOOL skipsPerUser = MatchTokenExcludesPerUserDbs(Token);

    if (!hsdb)
        return NULL;

    MatchAddInstalledDatabases(hsdb, TRUE, skipsPerUser, FALSE);
    MatchAddInstalledDatabases(hsdb, FALSE, skipsPerUser, TRUE);
    return hsdb;
}
