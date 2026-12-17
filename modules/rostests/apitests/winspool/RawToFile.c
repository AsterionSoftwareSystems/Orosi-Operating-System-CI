/*
 * PROJECT:     Orosi Print Spooler DLL API Tests
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     RAW job redirected to a file through StartDocPrinter
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winspool.h>

static const WCHAR wszPrinter[] = L"Dummy Printer On LPT1";

START_TEST(RawToFile)
{
    static const char szData[] = "ORO-RAW-JOB-0123456789\r\n\x1b%-12345X\x00\xff end";
    WCHAR wszFile[MAX_PATH];
    HANDLE hPrinter, hFile;
    DOC_INFO_1W DocInfo;
    DWORD dwJob, dwWritten, dwRead, dwError;
    char szRead[sizeof(szData) + 16];
    BOOL bRet;

    if (!OpenPrinterW((PWSTR)wszPrinter, &hPrinter, NULL))
    {
        skip("Printer is not installed (error %lu)\n", GetLastError());
        return;
    }

    GetTempPathW(MAX_PATH, wszFile);
    lstrcatW(wszFile, L"orosi-raw-job.prn");
    DeleteFileW(wszFile);

    DocInfo.pDocName = (PWSTR)L"Orosi RAW test";
    DocInfo.pOutputFile = wszFile;
    DocInfo.pDatatype = (PWSTR)L"RAW";

    SetLastError(0xDEADBEEF);
    dwJob = StartDocPrinterW(hPrinter, 1, (PBYTE)&DocInfo);
    dwError = GetLastError();
    ok(dwJob != 0, "StartDocPrinterW failed with error %lu\n", dwError);
    if (!dwJob)
    {
        ClosePrinter(hPrinter);
        return;
    }

    ok(StartPagePrinter(hPrinter), "StartPagePrinter failed with error %lu\n", GetLastError());
    dwWritten = 0;
    bRet = WritePrinter(hPrinter, (PVOID)szData, sizeof(szData), &dwWritten);
    ok(bRet && dwWritten == sizeof(szData), "WritePrinter: ret %d, written %lu, error %lu\n", bRet, dwWritten, GetLastError());
    ok(EndPagePrinter(hPrinter), "EndPagePrinter failed with error %lu\n", GetLastError());
    ok(EndDocPrinter(hPrinter), "EndDocPrinter failed with error %lu\n", GetLastError());
    ClosePrinter(hPrinter);

    /* A direct (unspooled) job is finished once EndDocPrinter returns; allow a short grace for spooled ones. */
    hFile = INVALID_HANDLE_VALUE;
    for (dwRead = 0; dwRead < 50; dwRead++)
    {
        hFile = CreateFileW(wszFile, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (hFile != INVALID_HANDLE_VALUE && GetFileSize(hFile, NULL) >= sizeof(szData))
            break;
        if (hFile != INVALID_HANDLE_VALUE)
            CloseHandle(hFile);
        hFile = INVALID_HANDLE_VALUE;
        Sleep(100);
    }

    ok(hFile != INVALID_HANDLE_VALUE, "Output file was not written (error %lu)\n", GetLastError());
    if (hFile != INVALID_HANDLE_VALUE)
    {
        dwRead = 0;
        ZeroMemory(szRead, sizeof(szRead));
        ReadFile(hFile, szRead, sizeof(szRead), &dwRead, NULL);
        ok(dwRead == sizeof(szData), "File has %lu bytes, expected %lu\n", dwRead, (DWORD)sizeof(szData));
        ok(dwRead == sizeof(szData) && memcmp(szRead, szData, sizeof(szData)) == 0, "File contents differ from the job data\n");
        CloseHandle(hFile);
    }

    DeleteFileW(wszFile);
}
