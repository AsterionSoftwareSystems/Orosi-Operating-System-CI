/*
 * PROJECT:     LiberNT kernel-mode tests - M3 file behaviour gate
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 */

#include <kmt_test.h>

#include "m3file_gate.h"

static
VOID
ExerciseFileOperations(VOID)
{
    static const CHAR Data[] = "m3-file-gate";
    CHAR Readback[sizeof(Data)];
    WCHAR Volume[8], Input[MAX_PATH], Store[MAX_PATH], Renamed[MAX_PATH];
    HANDLE File, Find;
    DWORD Bytes;
    WIN32_FIND_DATAW FindData;

    if (GetEnvironmentVariableW(L"M3FILE_GATE_VOLUME", Volume, RTL_NUMBER_OF(Volume)) < 2 ||
        Volume[1] != L':')
        StringCbCopyW(Volume, sizeof(Volume), L"C:");
    StringCbPrintfW(Input, sizeof(Input), L"%ls\\Program Files\\M3FileGate\\m3file-gate.txt", Volume);
    StringCbCopyW(Store, sizeof(Store), M3FILE_GATE_STORE_USER_PATH);
    StringCbPrintfW(Renamed, sizeof(Renamed), L"%ls\\Program Files\\M3FileGate\\m3file-gate-renamed.txt", Volume);
    CreateDirectoryW(L"C:\\Users\\Public\\M3FileGateStore", NULL);
    DeleteFileW(Store);
    DeleteFileW(Renamed);

    File = CreateFileW(Input,
                       GENERIC_READ | GENERIC_WRITE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE,
                       NULL,
                       CREATE_ALWAYS,
                       FILE_ATTRIBUTE_NORMAL,
                       NULL);
    ok(File != INVALID_HANDLE_VALUE, "redirected CreateFileW failed: %lu\n", GetLastError());
    if (File == INVALID_HANDLE_VALUE)
        return;

    Bytes = 0;
    ok(WriteFile(File, Data, sizeof(Data), &Bytes, NULL),
       "WriteFile failed: %lu\n", GetLastError());
    ok_eq_ulong(Bytes, (DWORD)sizeof(Data));
    SetFilePointer(File, 0, NULL, FILE_BEGIN);
    RtlZeroMemory(Readback, sizeof(Readback));
    Bytes = 0;
    ok(ReadFile(File, Readback, sizeof(Readback), &Bytes, NULL),
       "ReadFile failed: %lu\n", GetLastError());
    ok_eq_ulong(Bytes, (DWORD)sizeof(Data));
    ok(!memcmp(Readback, Data, sizeof(Data)), "redirected readback differs\n");
    {
        BYTE RenameBuffer[sizeof(FILE_RENAME_INFO) + 64];
        PFILE_RENAME_INFO RenameInfo = (PFILE_RENAME_INFO)RenameBuffer;

        RtlZeroMemory(RenameBuffer, sizeof(RenameBuffer));
        RenameInfo->ReplaceIfExists = TRUE;
        RenameInfo->RootDirectory = NULL;
        RenameInfo->FileNameLength = sizeof(L"m3file-gate-renamed.txt") - sizeof(WCHAR);
        RtlCopyMemory(RenameInfo->FileName,
                      L"m3file-gate-renamed.txt",
                      RenameInfo->FileNameLength);
        ok(SetFileInformationByHandle(File,
                                      FileRenameInfo,
                                      RenameInfo,
                                      sizeof(RenameBuffer)),
           "SetFileInformationByHandle(rename) failed: %lu\n", GetLastError());
    }
    ok(CloseHandle(File), "CloseHandle failed: %lu\n", GetLastError());

    ok(GetFileAttributesW(Store) != INVALID_FILE_ATTRIBUTES,
       "redirect target was not created: %ls (%lu)\n", Store, GetLastError());
    ok(MoveFileExW(Input, Renamed, MOVEFILE_REPLACE_EXISTING) ||
       GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_ACCESS_DENIED,
       "rename path returned unexpected error: %lu\n", GetLastError());

    Find = FindFirstFileW(L"C:\\Users\\Public\\M3FileGateStore\\*", &FindData);
    ok(Find != INVALID_HANDLE_VALUE, "store enumeration failed: %lu\n", GetLastError());
    if (Find != INVALID_HANDLE_VALUE)
    {
        FindNextFileW(Find, &FindData);
        FindClose(Find);
    }
}

START_TEST(M3FileGate)
{
    DWORD Error;

    Error = KmtLoadAndOpenDriver(L"M3FileGate", TRUE);
    ok_eq_int(Error, ERROR_SUCCESS);
    if (Error)
        return;

    Error = KmtSendToDriver(IOCTL_M3FILE_GATE_START);
    ok_eq_int(Error, ERROR_SUCCESS);
    if (!Error)
        ExerciseFileOperations();
    Error = KmtSendToDriver(IOCTL_M3FILE_GATE_CHECK);
    ok_eq_int(Error, ERROR_SUCCESS);
    Error = KmtSendToDriver(IOCTL_M3FILE_GATE_STOP);
    ok_eq_int(Error, ERROR_SUCCESS);
    KmtCloseDriver();
    KmtUnloadDriver();
}
