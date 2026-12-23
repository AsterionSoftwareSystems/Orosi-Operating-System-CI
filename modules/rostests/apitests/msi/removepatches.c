/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Removing a patch must leave the product installed
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>
#include <windows.h>
#include <msi.h>
#include <msidefs.h>
#include <msiquery.h>
#include <strsafe.h>

#define PRODUCT_CODE L"{84F1D7C2-3E5A-4B96-A08D-C7B2965E1F43}"
#define UNKNOWN_PRODUCT L"{11111111-2222-3333-4444-555555555555}"
#define PATCH_CODE L"{D5A90B3E-61F7-4C28-8E14-7F3B2C6D9A05}"

static const PCWSTR Queries[] =
{
    L"CREATE TABLE `Property` (`Property` CHAR(72) NOT NULL, `Value` CHAR(0) NOT NULL PRIMARY KEY `Property`)",
    L"CREATE TABLE `Directory` (`Directory` CHAR(72) NOT NULL, `Directory_Parent` CHAR(72), `DefaultDir` CHAR(255) NOT NULL PRIMARY KEY `Directory`)",
    L"CREATE TABLE `Component` (`Component` CHAR(72) NOT NULL, `ComponentId` CHAR(38), `Directory_` CHAR(72) NOT NULL, `Attributes` SHORT NOT NULL, `Condition` CHAR(255), `KeyPath` CHAR(72) PRIMARY KEY `Component`)",
    L"CREATE TABLE `Feature` (`Feature` CHAR(38) NOT NULL, `Feature_Parent` CHAR(38), `Title` CHAR(64), `Description` CHAR(255), `Display` SHORT, `Level` SHORT NOT NULL, `Directory_` CHAR(72), `Attributes` SHORT NOT NULL PRIMARY KEY `Feature`)",
    L"CREATE TABLE `FeatureComponents` (`Feature_` CHAR(38) NOT NULL, `Component_` CHAR(72) NOT NULL PRIMARY KEY `Feature_`, `Component_`)",
    L"CREATE TABLE `File` (`File` CHAR(72) NOT NULL, `Component_` CHAR(72) NOT NULL, `FileName` CHAR(255) NOT NULL, `FileSize` LONG NOT NULL, `Version` CHAR(72), `Language` CHAR(20), `Attributes` SHORT, `Sequence` SHORT NOT NULL PRIMARY KEY `File`)",
    L"CREATE TABLE `Media` (`DiskId` SHORT NOT NULL, `LastSequence` SHORT NOT NULL, `DiskPrompt` CHAR(64), `Cabinet` CHAR(255), `VolumeLabel` CHAR(32), `Source` CHAR(72) PRIMARY KEY `DiskId`)",
    L"CREATE TABLE `InstallExecuteSequence` (`Action` CHAR(72) NOT NULL, `Condition` CHAR(255), `Sequence` SHORT PRIMARY KEY `Action`)",
    L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductName', 'msi_apitest removepatches')",
    L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductVersion', '1.0.0')",
    L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductLanguage', '1033')",
    L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('Manufacturer', 'Orosi')",
    L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductCode', '" PRODUCT_CODE L"')",
    L"INSERT INTO `Directory` (`Directory`, `Directory_Parent`, `DefaultDir`) VALUES ('TARGETDIR', '', 'SourceDir')",
    L"INSERT INTO `Directory` (`Directory`, `Directory_Parent`, `DefaultDir`) VALUES ('APPDIR', 'TARGETDIR', '.')",
    L"INSERT INTO `Component` (`Component`, `ComponentId`, `Directory_`, `Attributes`, `KeyPath`) VALUES ('app', '{3A8E61D4-7C25-4F9B-B013-92D6E5A7C84F}', 'APPDIR', 0, '')",
    L"INSERT INTO `Feature` (`Feature`, `Display`, `Level`, `Attributes`) VALUES ('all', 1, 1, 0)",
    L"INSERT INTO `FeatureComponents` (`Feature_`, `Component_`) VALUES ('all', 'app')",
    L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('CostInitialize', 800)",
    L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('FileCost', 900)",
    L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('CostFinalize', 1000)",
    L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('InstallValidate', 1400)",
    L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('InstallInitialize', 1500)",
    L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('ProcessComponents', 1600)",
    L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('UnpublishFeatures', 1800)",
    L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('RegisterProduct', 6100)",
    L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('PublishFeatures', 6300)",
    L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('PublishProduct', 6400)",
    L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('InstallFinalize', 6600)",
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
            MsiCloseHandle(view);
        }
        if (!res)
            trace("query %u failed\n", i);
    }
    if (res && MsiGetSummaryInformationW(db, NULL, 5, &summary) == ERROR_SUCCESS)
    {
        res = MsiSummaryInfoSetPropertyW(summary, PID_TEMPLATE, VT_LPSTR, 0, NULL, L"Intel;1033") == ERROR_SUCCESS &&
              MsiSummaryInfoSetPropertyW(summary, PID_REVNUMBER, VT_LPSTR, 0, NULL,
                                         L"{B7D20E95-4A6C-4183-9F5E-61C3D8A2074B}") == ERROR_SUCCESS &&
              MsiSummaryInfoSetPropertyW(summary, PID_PAGECOUNT, VT_I4, 200, NULL, NULL) == ERROR_SUCCESS &&
              MsiSummaryInfoSetPropertyW(summary, PID_WORDCOUNT, VT_I4, 8, NULL, NULL) == ERROR_SUCCESS &&
              MsiSummaryInfoPersist(summary) == ERROR_SUCCESS;
        MsiCloseHandle(summary);
    }
    else
    {
        res = FALSE;
    }
    res = res && MsiDatabaseCommit(db) == ERROR_SUCCESS;
    MsiCloseHandle(db);
    return res;
}

static BOOL create_patch(PCWSTR path)
{
    MSIHANDLE db, summary;
    BOOL res = FALSE;

    DeleteFileW(path);
    if (MsiOpenDatabaseW(path, (LPCWSTR)((ULONG_PTR)MSIDBOPEN_CREATE + MSIDBOPEN_PATCHFILE), &db) != ERROR_SUCCESS)
        return FALSE;
    if (MsiGetSummaryInformationW(db, NULL, 5, &summary) == ERROR_SUCCESS)
    {
        res = MsiSummaryInfoSetPropertyW(summary, PID_TEMPLATE, VT_LPSTR, 0, NULL, PRODUCT_CODE) == ERROR_SUCCESS &&
              MsiSummaryInfoSetPropertyW(summary, PID_REVNUMBER, VT_LPSTR, 0, NULL, PATCH_CODE) == ERROR_SUCCESS &&
              MsiSummaryInfoSetPropertyW(summary, PID_WORDCOUNT, VT_I4, 1, NULL, NULL) == ERROR_SUCCESS &&
              MsiSummaryInfoPersist(summary) == ERROR_SUCCESS;
        MsiCloseHandle(summary);
    }
    res = res && MsiDatabaseCommit(db) == ERROR_SUCCESS;
    MsiCloseHandle(db);
    return res;
}

static DWORD run_msiexec(PCWSTR args)
{
    WCHAR cmd[MAX_PATH * 3], system[MAX_PATH];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD code = 0xdeadbeef;

    GetSystemDirectoryW(system, ARRAYSIZE(system));
    StringCchPrintfW(cmd, ARRAYSIZE(cmd), L"\"%ls\\msiexec.exe\" %ls /qn", system, args);
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
        return code;
    if (WaitForSingleObject(pi.hProcess, 60000) != WAIT_OBJECT_0)
        TerminateProcess(pi.hProcess, code);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code;
}

START_TEST(removepatches)
{
    WCHAR package[MAX_PATH], patch[MAX_PATH], missing[MAX_PATH], args[MAX_PATH * 2];
    const struct
    {
        PCWSTR patches;
        PCWSTR product;
        INSTALLTYPE type;
        UINT result;
    } tests[] =
    {
        { NULL, PRODUCT_CODE, INSTALLTYPE_SINGLE_INSTANCE, ERROR_INVALID_PARAMETER },
        { L"", PRODUCT_CODE, INSTALLTYPE_SINGLE_INSTANCE, ERROR_INVALID_PARAMETER },
        { PATCH_CODE, NULL, INSTALLTYPE_SINGLE_INSTANCE, ERROR_INVALID_PARAMETER },
        { PATCH_CODE, L"", INSTALLTYPE_SINGLE_INSTANCE, ERROR_INVALID_PARAMETER },
        { PATCH_CODE, L"bogus", INSTALLTYPE_SINGLE_INSTANCE, ERROR_INVALID_PARAMETER },
        { PATCH_CODE, PRODUCT_CODE, INSTALLTYPE_DEFAULT, ERROR_INVALID_PARAMETER },
        { PATCH_CODE, PRODUCT_CODE, INSTALLTYPE_NETWORK_IMAGE, ERROR_INVALID_PARAMETER },
        { PATCH_CODE, UNKNOWN_PRODUCT, INSTALLTYPE_SINGLE_INSTANCE, ERROR_UNKNOWN_PRODUCT },
        { missing, UNKNOWN_PRODUCT, INSTALLTYPE_SINGLE_INSTANCE, ERROR_UNKNOWN_PRODUCT },
        { PATCH_CODE, PRODUCT_CODE, INSTALLTYPE_SINGLE_INSTANCE, ERROR_UNKNOWN_PATCH },
        { PATCH_CODE L";" PATCH_CODE, PRODUCT_CODE, INSTALLTYPE_SINGLE_INSTANCE, ERROR_UNKNOWN_PATCH },
        { patch, PRODUCT_CODE, INSTALLTYPE_SINGLE_INSTANCE, ERROR_UNKNOWN_PATCH },
        { missing, PRODUCT_CODE, INSTALLTYPE_SINGLE_INSTANCE, ERROR_PATCH_PACKAGE_OPEN_FAILED },
        { package, PRODUCT_CODE, INSTALLTYPE_SINGLE_INSTANCE, ERROR_PATCH_PACKAGE_INVALID },
    };
    INSTALLSTATE state;
    UINT i, r;

    GetTempPathW(ARRAYSIZE(package), package);
    StringCchPrintfW(patch, ARRAYSIZE(patch), L"%lsmsirp.msp", package);
    StringCchPrintfW(missing, ARRAYSIZE(missing), L"%lsmsirp_missing.msp", package);
    StringCchCatW(package, ARRAYSIZE(package), L"msirp.msi");
    DeleteFileW(missing);

    MsiSetInternalUI(INSTALLUILEVEL_NONE, NULL);
    ok(create_patch(patch), "cannot create the patch\n");
    if (!create_package(package))
    {
        skip("Cannot create the test package\n");
        goto cleanup;
    }
    r = MsiInstallProductW(package, L"REMOVE=ALL");
    ok(r == ERROR_UNKNOWN_PRODUCT, "remove before the installation: got %u\n", r);
    r = MsiInstallProductW(package, NULL);
    ok(r == ERROR_SUCCESS, "install: got %u\n", r);
    if (r != ERROR_SUCCESS)
        goto cleanup;

    for (i = 0; i < ARRAYSIZE(tests); i++)
    {
        r = MsiRemovePatchesW(tests[i].patches, tests[i].product, tests[i].type, NULL);
        ok(r == tests[i].result, "%u: got %u, expected %u\n", i, r, tests[i].result);
    }
    r = MsiRemovePatchesA("{D5A90B3E-61F7-4C28-8E14-7F3B2C6D9A05}", "{84F1D7C2-3E5A-4B96-A08D-C7B2965E1F43}",
                          INSTALLTYPE_SINGLE_INSTANCE, NULL);
    ok(r == ERROR_UNKNOWN_PATCH, "MsiRemovePatchesA: got %u\n", r);

    r = run_msiexec(L"/package " PRODUCT_CODE L" /uninstall " PATCH_CODE);
    ok(r == ERROR_UNKNOWN_PATCH, "patch code: got %u\n", r);
    StringCchPrintfW(args, ARRAYSIZE(args), L"/package " PRODUCT_CODE L" /uninstall \"%ls\"", missing);
    r = run_msiexec(args);
    ok(r == ERROR_PATCH_PACKAGE_OPEN_FAILED, "patch file: got %u\n", r);
    StringCchPrintfW(args, ARRAYSIZE(args), L"/uninstall \"%ls\" /package " PRODUCT_CODE, missing);
    r = run_msiexec(args);
    ok(r == ERROR_PATCH_PACKAGE_OPEN_FAILED, "uninstall first: got %u\n", r);
    StringCchPrintfW(args, ARRAYSIZE(args), L"/package \"%ls\" /uninstall " PATCH_CODE, package);
    r = run_msiexec(args);
    ok(r == ERROR_UNKNOWN_PATCH, "package file: got %u\n", r);
    r = run_msiexec(L"/i " PRODUCT_CODE L" /uninstall " PATCH_CODE);
    ok(r == ERROR_UNKNOWN_PATCH, "/i: got %u\n", r);
    r = run_msiexec(L"/package " UNKNOWN_PRODUCT L" /uninstall " PATCH_CODE);
    ok(r == ERROR_UNKNOWN_PRODUCT, "unknown product: got %u\n", r);
    r = run_msiexec(L"/i " PRODUCT_CODE L" MSIPATCHREMOVE=" PATCH_CODE);
    ok(r == ERROR_UNKNOWN_PATCH, "MSIPATCHREMOVE: got %u\n", r);

    state = MsiQueryProductStateW(PRODUCT_CODE);
    ok(state == INSTALLSTATE_DEFAULT, "the product is in state %d\n", state);
    r = MsiInstallProductW(package, L"REMOVE=ALL");
    ok(r == ERROR_SUCCESS, "remove: got %u\n", r);
    r = MsiInstallProductW(package, L"REMOVE=ALL");
    ok(r == ERROR_UNKNOWN_PRODUCT, "remove twice: got %u\n", r);

cleanup:
    DeleteFileW(package);
    DeleteFileW(patch);
}
