/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Installation on a volume which gets full while a file is written
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>
#include <windows.h>
#include <fcntl.h>
#include <fci.h>
#include <msi.h>
#include <msidefs.h>
#include <msiquery.h>
#include <strsafe.h>

#define FILE_SIZE   (16 * 1024 * 1024)
#define FILLER_SIZE (24 * 1024 * 1024)
#define BIG_SIZE    (48 * 1024 * 1024)

static const PCWSTR Tables[] =
{
    L"CREATE TABLE `Property` (`Property` CHAR(72) NOT NULL, `Value` CHAR(0) NOT NULL PRIMARY KEY `Property`)",
    L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductName', 'msi_apitest diskfull')",
    L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductVersion', '1.0.0')",
    L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductLanguage', '1033')",
    L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('Manufacturer', 'Orosi')",
    L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductCode', '{C41D7E90-52AB-4B6F-8E3C-1D90A7F5B268}')",
    L"CREATE TABLE `Directory` (`Directory` CHAR(72) NOT NULL, `Directory_Parent` CHAR(72), `DefaultDir` CHAR(255) NOT NULL LOCALIZABLE PRIMARY KEY `Directory`)",
    L"INSERT INTO `Directory` (`Directory`, `Directory_Parent`, `DefaultDir`) VALUES ('TARGETDIR', '', 'SourceDir')",
    L"INSERT INTO `Directory` (`Directory`, `Directory_Parent`, `DefaultDir`) VALUES ('INSTALLDIR', 'TARGETDIR', '.')",
    L"CREATE TABLE `Feature` (`Feature` CHAR(38) NOT NULL, `Feature_Parent` CHAR(38), `Title` CHAR(64), `Description` CHAR(255), `Display` SHORT, `Level` SHORT NOT NULL, `Directory_` CHAR(72), `Attributes` SHORT NOT NULL PRIMARY KEY `Feature`)",
    L"INSERT INTO `Feature` (`Feature`, `Feature_Parent`, `Title`, `Description`, `Display`, `Level`, `Directory_`, `Attributes`) VALUES ('f', '', '', '', 0, 1, '', 0)",
    L"CREATE TABLE `Component` (`Component` CHAR(72) NOT NULL, `ComponentId` CHAR(38), `Directory_` CHAR(72) NOT NULL, `Attributes` SHORT NOT NULL, `Condition` CHAR(255), `KeyPath` CHAR(72) PRIMARY KEY `Component`)",
    L"INSERT INTO `Component` (`Component`, `ComponentId`, `Directory_`, `Attributes`, `Condition`, `KeyPath`) VALUES ('c', '{E7A3509B-64CF-4D18-9B72-0F8E5C2D3A16}', 'INSTALLDIR', 0, '', 'file')",
    L"CREATE TABLE `FeatureComponents` (`Feature_` CHAR(38) NOT NULL, `Component_` CHAR(72) NOT NULL PRIMARY KEY `Feature_`, `Component_`)",
    L"INSERT INTO `FeatureComponents` (`Feature_`, `Component_`) VALUES ('f', 'c')",
    L"CREATE TABLE `File` (`File` CHAR(72) NOT NULL, `Component_` CHAR(72) NOT NULL, `FileName` CHAR(255) NOT NULL LOCALIZABLE, `FileSize` LONG NOT NULL, `Version` CHAR(72), `Language` CHAR(20), `Attributes` SHORT, `Sequence` LONG NOT NULL PRIMARY KEY `File`)",
    L"CREATE TABLE `Media` (`DiskId` SHORT NOT NULL, `LastSequence` LONG NOT NULL, `DiskPrompt` CHAR(64), `Cabinet` CHAR(255), `VolumeLabel` CHAR(32), `Source` CHAR(72) PRIMARY KEY `DiskId`)",
    L"CREATE TABLE `InstallExecuteSequence` (`Action` CHAR(72) NOT NULL, `Condition` CHAR(255), `Sequence` SHORT PRIMARY KEY `Action`)",
    L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('CostInitialize', 100)",
    L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('FileCost', 200)",
    L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('CostFinalize', 300)",
    L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('InstallValidate', 400)",
    L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('InstallInitialize', 500)",
    L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('InstallFiles', 600)",
    L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('InstallFinalize', 700)",
    NULL
};
static WCHAR SourceDir[MAX_PATH], TargetDir[MAX_PATH], Package[MAX_PATH], Target[MAX_PATH], Cabinet[MAX_PATH];
static INT Reply, Retries, Count;
static UINT ErrorType, Error;
static WCHAR Filler[MAX_PATH];
static WCHAR Field2[MAX_PATH], Field3[32], Text[512];

static BOOL run_queries(MSIHANDLE db, const PCWSTR *queries)
{
    MSIHANDLE view;
    UINT r;

    for (; *queries; queries++)
    {
        r = MsiDatabaseOpenViewW(db, *queries, &view);
        if (r != ERROR_SUCCESS)
            return FALSE;
        r = MsiViewExecute(view, 0);
        MsiViewClose(view);
        MsiCloseHandle(view);
        if (r != ERROR_SUCCESS)
            return FALSE;
    }
    return TRUE;
}

static void * CDECL cab_alloc(ULONG size) { return HeapAlloc(GetProcessHeap(), 0, size); }
static void CDECL cab_free(void *mem) { HeapFree(GetProcessHeap(), 0, mem); }

static INT_PTR CDECL cab_open(char *name, int flags, int mode, int *err, void *user)
{
    HANDLE file = CreateFileA(name, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL,
                              (flags & _O_CREAT) ? CREATE_ALWAYS : OPEN_EXISTING, 0, NULL);
    return (INT_PTR)file;
}

static UINT CDECL cab_read(INT_PTR file, void *data, UINT size, int *err, void *user)
{
    DWORD done;
    return ReadFile((HANDLE)file, data, size, &done, NULL) ? done : ~0u;
}

static UINT CDECL cab_write(INT_PTR file, void *data, UINT size, int *err, void *user)
{
    DWORD done;
    return WriteFile((HANDLE)file, data, size, &done, NULL) ? done : ~0u;
}

static int CDECL cab_close(INT_PTR file, int *err, void *user) { return CloseHandle((HANDLE)file) ? 0 : -1; }
static LONG CDECL cab_seek(INT_PTR file, LONG dist, int type, int *err, void *user)
{
    return SetFilePointer((HANDLE)file, dist, NULL, type);
}
static int CDECL cab_delete(char *name, int *err, void *user) { return DeleteFileA(name) ? 0 : -1; }
static int CDECL cab_placed(CCAB *cab, char *name, LONG size, BOOL cont, void *user) { return 0; }
static LONG CDECL cab_status(UINT type, ULONG a, ULONG b, void *user) { return 0; }
static BOOL CDECL cab_next(CCAB *cab, ULONG prev, void *user) { return FALSE; }

static BOOL CDECL cab_temp(char *name, int size, void *user)
{
    char dir[MAX_PATH];
    return GetTempPathA(ARRAYSIZE(dir), dir) && GetTempFileNameA(dir, "cab", 0, name);
}

static INT_PTR CDECL cab_info(char *name, USHORT *date, USHORT *time, USHORT *attr, int *err, void *user)
{
    *date = (46 << 9) | (12 << 5) | 25;
    *time = 0;
    *attr = 0;
    return cab_open(name, _O_RDONLY, 0, err, user);
}

static BOOL create_big_file(void)
{
    static char block[65536];
    WCHAR path[MAX_PATH];
    HANDLE file;
    DWORD done, i;
    BOOL res = TRUE;

    StringCbPrintfW(path, sizeof(path), L"%ls\\big.dat", SourceDir);
    file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return FALSE;
    for (i = 0; res && i < FILE_SIZE / sizeof(block); i++)
        res = WriteFile(file, block, sizeof(block), &done, NULL) && done == sizeof(block);
    CloseHandle(file);
    return res;
}

static BOOL create_cabinet(void)
{
    char source[MAX_PATH], id[] = "file";
    CCAB cab = { 0 };
    ERF erf;
    HFCI fci;
    BOOL res;

    cab.cb = 0x40000000;
    cab.cbFolderThresh = 0x40000000;
    cab.iCab = 1;
    StringCbCopyA(cab.szCab, sizeof(cab.szCab), "big.cab");
    StringCbPrintfA(cab.szCabPath, sizeof(cab.szCabPath), "%ls\\", SourceDir);
    StringCbPrintfA(source, sizeof(source), "%ls\\big.dat", SourceDir);
    fci = FCICreate(&erf, cab_placed, cab_alloc, cab_free, cab_open, cab_read, cab_write, cab_close, cab_seek,
                    cab_delete, cab_temp, &cab, NULL);
    if (!fci)
        return FALSE;
    res = FCIAddFile(fci, source, id, FALSE, cab_next, cab_status, cab_info, tcompTYPE_MSZIP) &&
          FCIFlushCabinet(fci, FALSE, cab_next, cab_status);
    if (!res)
        trace("FCI error %d %d\n", erf.erfOper, erf.erfType);
    FCIDestroy(fci);
    return res;
}

static BOOL create_package(BOOL compressed, INT size)
{
    WCHAR file[512];
    PCWSTR rows[] = { file, compressed ?
        L"INSERT INTO `Media` (`DiskId`, `LastSequence`, `DiskPrompt`, `Cabinet`, `VolumeLabel`, `Source`) VALUES (1, 1, '', 'big.cab', 'DISK1', '')" :
        L"INSERT INTO `Media` (`DiskId`, `LastSequence`, `DiskPrompt`, `Cabinet`, `VolumeLabel`, `Source`) VALUES (1, 1, '', '', 'DISK1', '')",
        NULL };
    MSIHANDLE db, summary;
    BOOL res;

    StringCbPrintfW(file, sizeof(file), L"INSERT INTO `File` (`File`, `Component_`, `FileName`, `FileSize`, `Version`, `Language`, `Attributes`, `Sequence`) VALUES ('file', 'c', 'big.dat', %d, '', '', %d, 1)",
                    size, msidbFileAttributesVital | (compressed ? msidbFileAttributesCompressed : msidbFileAttributesNoncompressed));
    DeleteFileW(Package);
    if (MsiOpenDatabaseW(Package, (LPCWSTR)MSIDBOPEN_CREATE, &db) != ERROR_SUCCESS)
        return FALSE;
    res = run_queries(db, Tables) && run_queries(db, rows);
    if (res && MsiGetSummaryInformationW(db, NULL, 5, &summary) == ERROR_SUCCESS)
    {
        res = MsiSummaryInfoSetPropertyW(summary, PID_TEMPLATE, VT_LPSTR, 0, NULL, L"Intel;1033") == ERROR_SUCCESS &&
              MsiSummaryInfoSetPropertyW(summary, PID_REVNUMBER, VT_LPSTR, 0, NULL,
                                         L"{91B6E2D4-3F7A-4C05-A8D1-6E2F9B7C4508}") == ERROR_SUCCESS &&
              MsiSummaryInfoSetPropertyW(summary, PID_PAGECOUNT, VT_I4, 200, NULL, NULL) == ERROR_SUCCESS &&
              MsiSummaryInfoSetPropertyW(summary, PID_WORDCOUNT, VT_I4, 0, NULL, NULL) == ERROR_SUCCESS &&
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

static void fill_volume(void)
{
    HANDLE file = CreateFileW(Filler, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);

    ok(SetFilePointer(file, FILLER_SIZE, NULL, FILE_BEGIN) == FILLER_SIZE && SetEndOfFile(file),
       "Cannot fill the volume: %lu\n", GetLastError());
    CloseHandle(file);
}

static INT CALLBACK message_handler(void *context, UINT type, MSIHANDLE record)
{
    BOOL *fill = context;
    WCHAR action[32];
    DWORD size;

    switch (type & 0xff000000)
    {
        case INSTALLMESSAGE_ACTIONSTART:
            size = ARRAYSIZE(action);
            if (*fill && MsiRecordGetStringW(record, 1, action, &size) == ERROR_SUCCESS && !wcscmp(action, L"InstallFiles"))
            {
                *fill = FALSE;
                fill_volume();
            }
            break;

        case INSTALLMESSAGE_ERROR:
        case INSTALLMESSAGE_FATALEXIT:
        case INSTALLMESSAGE_OUTOFDISKSPACE:
            Count++;
            ErrorType = type;
            Error = MsiRecordGetInteger(record, 1);
            size = ARRAYSIZE(Field2);
            MsiRecordGetStringW(record, 2, Field2, &size);
            size = ARRAYSIZE(Field3);
            MsiRecordGetStringW(record, 3, Field3, &size);
            size = ARRAYSIZE(Text);
            MsiRecordGetStringW(record, 0, Text, &size);
            if (Retries)
            {
                Retries--;
                return IDRETRY;
            }
            return Reply;
    }
    return 0;
}

static ULONG digits(PCWSTR text)
{
    ULONG value = 0;

    for (; *text; text++)
    {
        if (*text >= '0' && *text <= '9')
            value = value * 10 + *text - '0';
    }
    return value;
}

static BOOL find_volume(void)
{
    WCHAR root[] = L"C:\\", label[32];

    for (; root[0] <= 'Z'; root[0]++)
    {
        if (GetVolumeInformationW(root, label, ARRAYSIZE(label), NULL, NULL, NULL, NULL, 0) && !wcscmp(label, L"MSIFULL"))
        {
            StringCbPrintfW(TargetDir, sizeof(TargetDir), L"%lstarget", root);
            StringCbPrintfW(Target, sizeof(Target), L"%ls\\big.dat", TargetDir);
            StringCbPrintfW(Filler, sizeof(Filler), L"%lsfiller.dat", root);
            return TRUE;
        }
    }
    return FALSE;
}

static void test_install(BOOL compressed, INT size, BOOL existing, INT reply, INT retries, UINT expected)
{
    WCHAR properties[MAX_PATH + 32], volume[3] = { Target[0], ':', 0 };
    INSTALLUI_HANDLER_RECORD old;
    BOOL fill = size == FILE_SIZE;
    ULARGE_INTEGER time;
    FILETIME now;
    char data[8] = "";
    HANDLE file;
    DWORD done = 0;
    UINT r;

    winetest_push_context("compressed %d, size %d, existing %d, reply %d, retries %d",
                          compressed, size, existing, reply, retries);
    ok(create_package(compressed, size), "Cannot create the package\n");
    CreateDirectoryW(TargetDir, NULL);
    DeleteFileW(Target);
    DeleteFileW(Filler);
    if (existing)
    {
        file = CreateFileW(Target, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        ok(WriteFile(file, "old", 3, &done, NULL) && done == 3, "WriteFile failed: %lu\n", GetLastError());
        GetSystemTimeAsFileTime(&now);
        time.LowPart = now.dwLowDateTime;
        time.HighPart = now.dwHighDateTime;
        time.QuadPart -= 864000000000ull;
        now.dwLowDateTime = time.LowPart;
        now.dwHighDateTime = time.HighPart;
        ok(SetFileTime(file, NULL, NULL, &now), "SetFileTime failed: %lu\n", GetLastError());
        CloseHandle(file);
    }
    Count = Error = ErrorType = 0;
    Field2[0] = Field3[0] = Text[0] = 0;
    Reply = reply;
    Retries = retries;
    MsiSetExternalUIRecord(message_handler, INSTALLLOGMODE_ERROR | INSTALLLOGMODE_FATALEXIT |
                                            INSTALLLOGMODE_OUTOFDISKSPACE | INSTALLLOGMODE_ACTIONSTART, &fill, &old);
    StringCbPrintfW(properties, sizeof(properties), L"INSTALLDIR=\"%ls\"", TargetDir);
    r = MsiInstallProductW(Package, properties);
    MsiSetExternalUIRecord(NULL, 0, NULL, NULL);
    if (existing && size == FILE_SIZE && broken(r == ERROR_SUCCESS))
    {
        /* Windows only logs the error and leaves a damaged file */
        winetest_pop_context();
        return;
    }
    ok(r == expected, "expected %u, got %u\n", expected, r);

    file = CreateFileW(Target, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    ok((file != INVALID_HANDLE_VALUE) == existing, "file %p\n", file);
    if (file != INVALID_HANDLE_VALUE)
    {
        ReadFile(file, data, 4, &done, NULL);
        CloseHandle(file);
        ok(!strcmp(data, "old"), "got '%s'\n", data);
    }
    ok(Count == retries + 1, "got %d messages\n", Count);
    if (size == FILE_SIZE)
    {
        ok(ErrorType == (INSTALLMESSAGE_ERROR | MB_RETRYCANCEL), "got %#x\n", ErrorType);
        ok(Error == 1307, "got %u\n", Error);
        ok(!_wcsicmp(Field2, Target), "got %ls\n", Field2);
        ok(wcsstr(Text, L"[2]") != NULL, "got %ls\n", Text);
    }
    else
    {
        ok(ErrorType == (INSTALLMESSAGE_OUTOFDISKSPACE | MB_RETRYCANCEL), "got %#x\n", ErrorType);
        ok(Error == 1601, "got %u\n", Error);
        ok(!_wcsicmp(Field2, volume), "got %ls\n", Field2);
        ok(digits(Field3) == BIG_SIZE / 1024, "got %ls\n", Field3);
        ok(wcsstr(Text, L"[3] KB") != NULL && wcsstr(Text, L"[4] KB") != NULL, "got %ls\n", Text);
    }
    winetest_pop_context();
}

START_TEST(diskfull)
{
    WCHAR temp[MAX_PATH], path[MAX_PATH];
    INT i;

    if (!find_volume())
    {
        skip("No small volume with the label MSIFULL\n");
        return;
    }
    GetTempPathW(ARRAYSIZE(temp), temp);
    StringCbPrintfW(SourceDir, sizeof(SourceDir), L"%lsmsi_diskfull%lu", temp, GetTickCount());
    StringCbPrintfW(Package, sizeof(Package), L"%ls\\diskfull.msi", SourceDir);
    StringCbPrintfW(Cabinet, sizeof(Cabinet), L"%ls\\big.cab", SourceDir);
    CreateDirectoryW(SourceDir, NULL);
    MsiSetInternalUI(INSTALLUILEVEL_NONE, NULL);

    ok(create_big_file(), "Cannot create the file: %lu\n", GetLastError());
    ok(create_cabinet(), "Cannot create the cabinet\n");
    for (i = 0; i < 2; i++)
    {
        test_install(i, BIG_SIZE, FALSE, 0, 0, ERROR_INSTALL_FAILURE);
        test_install(i, BIG_SIZE, TRUE, 0, 0, ERROR_INSTALL_FAILURE);
        test_install(i, BIG_SIZE, FALSE, IDCANCEL, 0, ERROR_INSTALL_USEREXIT);
        test_install(i, BIG_SIZE, FALSE, IDCANCEL, 2, ERROR_INSTALL_USEREXIT);
        test_install(i, FILE_SIZE, FALSE, 0, 0, ERROR_INSTALL_FAILURE);
        test_install(i, FILE_SIZE, TRUE, 0, 0, ERROR_INSTALL_FAILURE);
        test_install(i, FILE_SIZE, FALSE, IDCANCEL, 0, ERROR_INSTALL_FAILURE);
        test_install(i, FILE_SIZE, FALSE, IDCANCEL, 2, ERROR_INSTALL_FAILURE);
    }

    StringCbPrintfW(path, sizeof(path), L"%ls\\big.dat", SourceDir);
    DeleteFileW(path);
    DeleteFileW(Cabinet);
    DeleteFileW(Package);
    DeleteFileW(Target);
    DeleteFileW(Filler);
    RemoveDirectoryW(SourceDir);
    RemoveDirectoryW(TargetDir);
}
