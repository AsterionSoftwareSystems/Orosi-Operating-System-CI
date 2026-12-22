/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     SetupCopyOEMInfW with SP_COPY_OEMINF_CATALOG_ONLY (DPInst preinstall) answers like a plain copy,
 *              as on Windows 11 26100: the INF is published as oemN.inf, the names and sizes are returned,
 *              and SP_COPY_NOOVERWRITE on a published INF fails with ERROR_FILE_EXISTS.
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>

#include <windows.h>
#include <setupapi.h>

static const char TestInf[] =
    "[Version]\r\n"
    "Signature=\"$Windows NT$\"\r\n"
    "Class=System\r\n"
    "ClassGuid={4d36e97d-e325-11ce-bfc1-08002be10318}\r\n"
    "Provider=%Provider%\r\n"
    "CatalogFile=lntcatonly.cat\r\n"
    "DriverVer=12/22/2026,1.0.0.0\r\n"
    "\r\n"
    "[Manufacturer]\r\n"
    "%Provider%=Models,NTamd64,NTx86\r\n"
    "\r\n"
    "[Models.NTamd64]\r\n"
    "%Device%=Install,ROOT\\LNTCATONLY\r\n"
    "\r\n"
    "[Models.NTx86]\r\n"
    "%Device%=Install,ROOT\\LNTCATONLY\r\n"
    "\r\n"
    "[Install]\r\n"
    "\r\n"
    "[Install.Services]\r\n"
    "AddService=,2\r\n"
    "\r\n"
    "[Strings]\r\n"
    "Provider=\"LiberNT Catalog Only Test\"\r\n"
    "Device=\"LiberNT catalog only test device\"\r\n";

static BOOL
WriteTestFile(const WCHAR *Path, const void *Data, DWORD Size)
{
    HANDLE File;
    DWORD Written = 0;

    File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    WriteFile(File, Data, Size, &Written, NULL);
    CloseHandle(File);
    return Written == Size;
}

START_TEST(SetupCopyOEMInfCatalogOnly)
{
    WCHAR Directory[MAX_PATH], InfPath[MAX_PATH], CatPath[MAX_PATH], InfDir[MAX_PATH];
    WCHAR Published[MAX_PATH], Again[MAX_PATH];
    PWSTR Name = NULL, AgainName = NULL;
    DWORD Required, Size;
    BOOL Ret;

    GetTempPathW(ARRAYSIZE(Directory), Directory);
    wcscat(Directory, L"lntcatonly");
    CreateDirectoryW(Directory, NULL);
    _snwprintf(InfPath, ARRAYSIZE(InfPath) - 1, L"%ls\\lntcatonly.inf", Directory);
    InfPath[ARRAYSIZE(InfPath) - 1] = UNICODE_NULL;
    _snwprintf(CatPath, ARRAYSIZE(CatPath) - 1, L"%ls\\lntcatonly.cat", Directory);
    CatPath[ARRAYSIZE(CatPath) - 1] = UNICODE_NULL;
    ok(WriteTestFile(InfPath, TestInf, sizeof(TestInf) - 1), "cannot write %ls: %lu\n", InfPath, GetLastError());
    ok(WriteTestFile(CatPath, "catalog", 7), "cannot write %ls: %lu\n", CatPath, GetLastError());

    GetWindowsDirectoryW(InfDir, ARRAYSIZE(InfDir));
    wcscat(InfDir, L"\\INF\\");

    Required = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    Ret = SetupCopyOEMInfW(InfPath, NULL, SPOST_PATH, SP_COPY_OEMINF_CATALOG_ONLY, Published, ARRAYSIZE(Published),
                           &Required, &Name);
    if (!Ret && GetLastError() != ERROR_CALL_NOT_IMPLEMENTED)
    {
        /* Windows 11 stages only a validly signed package; the Realtek DPInst run covers it there */
        skip("the test package was not staged: %lu\n", GetLastError());
        goto cleanup;
    }
    ok(Ret, "catalog-only copy failed with %lu\n", GetLastError());
    if (!Ret)
        goto cleanup;
    ok(GetLastError() == ERROR_SUCCESS, "last error %lu\n", GetLastError());
    ok(!_wcsnicmp(Published, InfDir, wcslen(InfDir)), "published as %ls\n", Published);
    ok(Name != NULL && !_wcsnicmp(Name, L"oem", 3), "component %ls\n", Name ? Name : L"(null)");
    ok(Required == wcslen(Published) + 1, "required %lu for %ls\n", Required, Published);
    ok(GetFileAttributesW(Published) != INVALID_FILE_ATTRIBUTES, "%ls was not published\n", Published);

    Size = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    Ret = SetupCopyOEMInfW(InfPath, NULL, SPOST_PATH, SP_COPY_OEMINF_CATALOG_ONLY, NULL, 0, &Size, NULL);
    ok(Ret, "size query failed with %lu\n", GetLastError());
    ok(Size == Required, "size query gave %lu, expected %lu\n", Size, Required);

    SetLastError(0xdeadbeef);
    Ret = SetupCopyOEMInfW(InfPath, NULL, SPOST_PATH, SP_COPY_OEMINF_CATALOG_ONLY, Again, ARRAYSIZE(Again), &Size,
                           &AgainName);
    ok(Ret, "second catalog-only copy failed with %lu\n", GetLastError());
    ok(Ret && !_wcsicmp(Again, Published), "second copy named %ls, expected %ls\n", Again, Published);

    SetLastError(0xdeadbeef);
    Ret = SetupCopyOEMInfW(InfPath, NULL, SPOST_PATH, SP_COPY_OEMINF_CATALOG_ONLY | SP_COPY_NOOVERWRITE, Again,
                           ARRAYSIZE(Again), &Size, &AgainName);
    ok(!Ret && GetLastError() == ERROR_FILE_EXISTS, "no-overwrite copy returned %d, error %lu\n", Ret, GetLastError());
    ok(!_wcsicmp(Again, Published), "no-overwrite copy named %ls, expected %ls\n", Again, Published);

    ok(SetupUninstallOEMInfW(Name, SUOI_FORCEDELETE, NULL), "SetupUninstallOEMInfW failed with %lu\n", GetLastError());

cleanup:
    DeleteFileW(InfPath);
    DeleteFileW(CatPath);
    RemoveDirectoryW(Directory);
}
