/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     The log of an installation and the Logging policy
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>
#include <windows.h>
#include <msi.h>
#include <msidefs.h>
#include <msiquery.h>
#include <strsafe.h>

#define POLICY L"SOFTWARE\\Policies\\Microsoft\\Windows\\Installer"

#define SEQUENCE(action, number) \
    L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('" action L"', " number L")"

static const PCWSTR Queries[] =
{
    L"CREATE TABLE `Property` (`Property` CHAR(72) NOT NULL, `Value` CHAR(0) NOT NULL PRIMARY KEY `Property`)",
    L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductCode', '{A2C1E7D4-5B36-4F0A-8E19-70D3B6F2C501}')",
    L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductName', 'msi_apitest logpolicy')",
    L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductVersion', '1.0.0')",
    L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductLanguage', '1033')",
    L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('Manufacturer', 'Orosi')",
    L"CREATE TABLE `Directory` (`Directory` CHAR(72) NOT NULL, `Directory_Parent` CHAR(72), `DefaultDir` CHAR(255) NOT NULL LOCALIZABLE PRIMARY KEY `Directory`)",
    L"INSERT INTO `Directory` (`Directory`, `Directory_Parent`, `DefaultDir`) VALUES ('TARGETDIR', '', 'SourceDir')",
    L"CREATE TABLE `Feature` (`Feature` CHAR(38) NOT NULL, `Feature_Parent` CHAR(38), `Title` CHAR(64), `Description` CHAR(255), `Display` SHORT, `Level` SHORT NOT NULL, `Directory_` CHAR(72), `Attributes` SHORT NOT NULL PRIMARY KEY `Feature`)",
    L"INSERT INTO `Feature` (`Feature`, `Feature_Parent`, `Title`, `Description`, `Display`, `Level`, `Directory_`, `Attributes`) VALUES ('f', '', '', '', 0, 1, '', 0)",
    L"CREATE TABLE `Component` (`Component` CHAR(72) NOT NULL, `ComponentId` CHAR(38), `Directory_` CHAR(72) NOT NULL, `Attributes` SHORT NOT NULL, `Condition` CHAR(255), `KeyPath` CHAR(72) PRIMARY KEY `Component`)",
    L"INSERT INTO `Component` (`Component`, `ComponentId`, `Directory_`, `Attributes`) VALUES ('c', '{A2C1E7D4-5B36-4F0A-8E19-70D3B6F2C502}', 'TARGETDIR', 0)",
    L"CREATE TABLE `FeatureComponents` (`Feature_` CHAR(38) NOT NULL, `Component_` CHAR(72) NOT NULL PRIMARY KEY `Feature_`, `Component_`)",
    L"INSERT INTO `FeatureComponents` (`Feature_`, `Component_`) VALUES ('f', 'c')",
    L"CREATE TABLE `File` (`File` CHAR(72) NOT NULL, `Component_` CHAR(72) NOT NULL, `FileName` CHAR(255) NOT NULL LOCALIZABLE, `FileSize` LONG NOT NULL, `Version` CHAR(72), `Language` CHAR(20), `Attributes` SHORT, `Sequence` LONG NOT NULL PRIMARY KEY `File`)",
    L"CREATE TABLE `Media` (`DiskId` SHORT NOT NULL, `LastSequence` LONG NOT NULL, `DiskPrompt` CHAR(64), `Cabinet` CHAR(255), `VolumeLabel` CHAR(32), `Source` CHAR(72) PRIMARY KEY `DiskId`)",
    L"INSERT INTO `Media` (`DiskId`, `LastSequence`) VALUES (1, 0)",
    L"CREATE TABLE `InstallExecuteSequence` (`Action` CHAR(72) NOT NULL, `Condition` CHAR(255), `Sequence` SHORT PRIMARY KEY `Action`)",
    SEQUENCE(L"CostInitialize", L"100"),
    SEQUENCE(L"FileCost", L"200"),
    SEQUENCE(L"CostFinalize", L"300"),
    SEQUENCE(L"InstallValidate", L"350"),
    SEQUENCE(L"InstallInitialize", L"400"),
    SEQUENCE(L"InstallFinalize", L"600"),
};

static BOOL create_package(PCWSTR path)
{
    MSIHANDLE db, view, summary;
    BOOL res = TRUE;
    UINT i;

    DeleteFileW(path);
    if (MsiOpenDatabaseW(path, (LPCWSTR)MSIDBOPEN_CREATE, &db) != ERROR_SUCCESS)
        return FALSE;
    for (i = 0; res && i < ARRAYSIZE(Queries); i++)
    {
        res = MsiDatabaseOpenViewW(db, Queries[i], &view) == ERROR_SUCCESS;
        if (res)
        {
            res = MsiViewExecute(view, 0) == ERROR_SUCCESS;
            MsiViewClose(view);
            MsiCloseHandle(view);
        }
        if (!res)
            trace("Query %u failed\n", i);
    }
    res = res && MsiGetSummaryInformationW(db, NULL, 5, &summary) == ERROR_SUCCESS;
    if (res)
    {
        res = MsiSummaryInfoSetPropertyW(summary, PID_TEMPLATE, VT_LPSTR, 0, NULL, L"Intel;1033") == ERROR_SUCCESS &&
              MsiSummaryInfoSetPropertyW(summary, PID_REVNUMBER, VT_LPSTR, 0, NULL, L"{A2C1E7D4-5B36-4F0A-8E19-70D3B6F2C503}") == ERROR_SUCCESS &&
              MsiSummaryInfoSetPropertyW(summary, PID_PAGECOUNT, VT_I4, 200, NULL, NULL) == ERROR_SUCCESS &&
              MsiSummaryInfoSetPropertyW(summary, PID_WORDCOUNT, VT_I4, 0, NULL, NULL) == ERROR_SUCCESS &&
              MsiSummaryInfoPersist(summary) == ERROR_SUCCESS;
        MsiCloseHandle(summary);
    }
    res = res && MsiDatabaseCommit(db) == ERROR_SUCCESS;
    MsiCloseHandle(db);
    return res;
}

static PWSTR read_log(PCWSTR path)
{
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    DWORD size, read = 0;
    PWSTR text;

    if (file == INVALID_HANDLE_VALUE)
        return NULL;
    size = GetFileSize(file, NULL);
    text = calloc(1, size + 2 * sizeof(WCHAR));
    if (text)
        ReadFile(file, text, size, &read, NULL);
    CloseHandle(file);
    return text;
}

static UINT count_text(PCWSTR text, PCWSTR part)
{
    UINT count = 0;

    while ((text = wcsstr(text, part)))
    {
        count++;
        text += wcslen(part);
    }
    return count;
}

static void check_log(PCSTR what, PCWSTR path, BOOL verbose, BOOL actions, BOOL properties, UINT runs)
{
    PCWSTR kind = verbose ? L"Verbose logging" : L"Logging";
    WCHAR line[64], *text = read_log(path), *last, *value;
    UINT count;

    ok(text != NULL, "%s: no log %ls\n", what, path);
    if (!text)
        return;
    ok(text[0] == 0xfeff, "%s: begins with %x\n", what, text[0]);
    StringCbPrintfW(line, sizeof(line), L"=== %ls started: ", kind);
    ok(wcsstr(text, line) != NULL, "%s: begins with '%.60ls'\n", what, text + 1);
    last = text + wcslen(text);
    ok(last - text > 2 && !wcscmp(last - 2, L"\r\n"), "%s: no line end\n", what);
    while (last - text > 2 && !wcscmp(last - 2, L"\r\n"))
    {
        last -= 2;
        *last = 0;
    }
    StringCbPrintfW(line, sizeof(line), L"\n=== %ls stopped: ", kind);
    ok(wcsstr(text, line) != NULL, "%s: no end\n", what);
    count = count_text(text, L": InstallValidate.");
    ok(!count == !actions, "%s: %u lines of actions\n", what, count);
    if (runs)
    {
        count = count_text(text, L"Action start ");
        ok(count == runs * 7, "%s: %u starts of actions\n", what, count);
        for (value = text; count != runs * 7 && (value = wcsstr(value, L"Action start ")); value++)
            trace("%.45ls\n", value);
    }
    value = wcsstr(text, L"Property(S): MsiLogFileLocation = ");
    ok(!value == !properties, "%s: '%.100ls'\n", what, value ? value : L"no property");
    if (value)
    {
        value[wcscspn(value, L"\r")] = 0;
        ok(wcschr(value, ':') && wcsrchr(value, '\\') && !_wcsicmp(wcsrchr(value, '\\'), wcsrchr(path, '\\')),
           "%s: '%ls', expected %ls\n", what, value, path);
    }
    free(text);
}

/* The number of policy logs, and the path of the last one */
static UINT take_logs(PCWSTR temp, PWSTR found)
{
    WCHAR pattern[MAX_PATH];
    WIN32_FIND_DATAW data;
    UINT count = 0;
    HANDLE find;

    StringCbPrintfW(pattern, sizeof(pattern), L"%lsMSI*.LOG", temp);
    find = FindFirstFileW(pattern, &data);
    if (find == INVALID_HANDLE_VALUE)
        return 0;
    do
    {
        count++;
        StringCchPrintfW(found, MAX_PATH, L"%ls%ls", temp, data.cFileName);
    } while (FindNextFileW(find, &data));
    FindClose(find);
    return count;
}

static INT CALLBACK handler(LPVOID context, UINT type, LPCWSTR message)
{
    return IDOK;
}

static const struct
{
    PCWSTR letters;
    DWORD type;
    BOOL logged, verbose, actions, properties;
} Rows[] =
{
    { L"voicewarmupx", REG_SZ, TRUE, TRUE, TRUE, TRUE },
    { L"VOICEWARMUP", REG_SZ, TRUE, TRUE, TRUE, TRUE },
    { L"v", REG_SZ, TRUE, TRUE, TRUE, FALSE },
    { L"v", REG_EXPAND_SZ, TRUE, TRUE, TRUE, FALSE },
    { L"i", REG_SZ, TRUE, FALSE, TRUE, FALSE },
    { L"x", REG_SZ, TRUE, FALSE, TRUE, FALSE },
    { L"p", REG_SZ, TRUE, FALSE, FALSE, TRUE },
    { L"o", REG_SZ, TRUE, FALSE, FALSE, FALSE },
    { L"a", REG_SZ, TRUE, FALSE, FALSE, FALSE },
    { L"r", REG_SZ, TRUE, FALSE, FALSE, FALSE },
    { L"c", REG_SZ, TRUE, FALSE, FALSE, FALSE },
    { L"iz", REG_SZ, FALSE },
    { L"i*", REG_SZ, FALSE },
    { L"i!", REG_SZ, TRUE, FALSE, TRUE, FALSE },
    { L"i+", REG_SZ, FALSE },
    { L"i ", REG_SZ, FALSE },
    { L"", REG_SZ, FALSE },
};

static void set_policy(HKEY key, PCWSTR letters, DWORD type)
{
    LONG r = RegSetValueExW(key, L"Logging", 0, type, (const BYTE *)letters, (wcslen(letters) + 1) * sizeof(WCHAR));

    ok(r == ERROR_SUCCESS, "Policy: %ld\n", r);
}

static void test_policy(HKEY key, PCWSTR package, PCWSTR temp)
{
    WCHAR path[MAX_PATH];
    CHAR what[32];
    UINT i, r;

    for (i = 0; i < ARRAYSIZE(Rows); i++)
    {
        StringCbPrintfA(what, sizeof(what), "'%ls' type %lu", Rows[i].letters, Rows[i].type);
        set_policy(key, Rows[i].letters, Rows[i].type);
        r = MsiInstallProductW(package, NULL);
        ok(r == ERROR_SUCCESS, "%s: install %u\n", what, r);
        r = take_logs(temp, path);
        ok(r == Rows[i].logged, "%s: %u logs\n", what, r);
        if (r == 1)
        {
            if (Rows[i].logged)
                check_log(what, path, Rows[i].verbose, Rows[i].actions, Rows[i].properties, 0);
            DeleteFileW(path);
        }
    }
}

static void test_own_log(HKEY key, PCWSTR package, PCWSTR temp, DWORD attributes)
{
    WCHAR path[MAX_PATH], found[MAX_PATH];
    UINT r;

    set_policy(key, L"v", REG_SZ);
    StringCbPrintfW(path, sizeof(path), L"%lslogpolicy.txt", temp);
    r = MsiEnableLogW(INSTALLLOGMODE_INFO | INSTALLLOGMODE_PROPERTYDUMP, path, attributes);
    ok(r == ERROR_SUCCESS, "MsiEnableLog: %u\n", r);
    r = MsiInstallProductW(package, NULL);
    ok(r == ERROR_SUCCESS, "Install: %u\n", r);
    r = MsiInstallProductW(package, NULL);
    ok(r == ERROR_SUCCESS, "Install: %u\n", r);
    MsiEnableLogW(0, NULL, 0);
    r = take_logs(temp, found);
    ok(r == 0, "%u policy logs\n", r);
    if (r == 1)
        DeleteFileW(found);
    check_log(attributes ? "own log, append" : "own log", path, FALSE, TRUE, TRUE, attributes ? 2 : 1);
    DeleteFileW(path);
}

static void test_handler(HKEY key, PCWSTR package, PCWSTR temp)
{
    INSTALLUI_HANDLERW previous;
    WCHAR path[MAX_PATH];
    UINT r;

    set_policy(key, L"ip", REG_SZ);
    previous = MsiSetExternalUIW(handler, INSTALLLOGMODE_INFO, NULL);
    r = MsiInstallProductW(package, NULL);
    ok(r == ERROR_SUCCESS, "Install: %u\n", r);
    MsiSetExternalUIW(previous, 0, NULL);
    r = take_logs(temp, path);
    ok(r == 1, "%u logs\n", r);
    if (r == 1)
    {
        check_log("external handler", path, FALSE, TRUE, TRUE, 0);
        DeleteFileW(path);
    }
}

START_TEST(logpolicy)
{
    WCHAR temp[MAX_PATH], package[MAX_PATH], found[MAX_PATH];
    BYTE saved[256];
    DWORD type, size = sizeof(saved), disposition;
    LONG r, had;
    HKEY key;

    r = RegCreateKeyExW(HKEY_LOCAL_MACHINE, POLICY, 0, NULL, 0, KEY_READ | KEY_WRITE | KEY_WOW64_64KEY, NULL, &key, &disposition);
    if (r)
    {
        skip("Cannot set the policy without administrator rights: %ld\n", r);
        return;
    }
    had = RegQueryValueExW(key, L"Logging", NULL, &type, saved, &size);
    MsiSetInternalUI(INSTALLUILEVEL_NONE, NULL);
    GetTempPathW(ARRAYSIZE(package), package);
    GetLongPathNameW(package, temp, ARRAYSIZE(temp));
    StringCbPrintfW(package, sizeof(package), L"%lslogpolicy.msi", temp);
    if (take_logs(temp, found))
        skip("The temporary folder has installer logs\n");
    else if (!create_package(package))
        skip("Cannot create the package\n");
    else
    {
        test_policy(key, package, temp);
        test_own_log(key, package, temp, 0);
        test_own_log(key, package, temp, INSTALLLOGATTRIBUTES_APPEND);
        test_handler(key, package, temp);
    }
    DeleteFileW(package);
    if (had == ERROR_SUCCESS)
        RegSetValueExW(key, L"Logging", 0, type, saved, size);
    else
        RegDeleteValueW(key, L"Logging");
    RegCloseKey(key);
    if (disposition == REG_CREATED_NEW_KEY)
        RegDeleteKeyExW(HKEY_LOCAL_MACHINE, POLICY, KEY_WOW64_64KEY, 0);
}
