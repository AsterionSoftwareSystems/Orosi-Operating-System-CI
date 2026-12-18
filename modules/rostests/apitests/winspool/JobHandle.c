/*
 * PROJECT:     Orosi Print Spooler DLL API Tests
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Only the owner of a job may open a "Printer, Job N" handle to it
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winspool.h>
#include <lm.h>
#include <stdio.h>

static const WCHAR wszPrinter[] = L"Dummy Printer On LPT1";
static const WCHAR wszUser[] = L"OrosiJobTest";
static const WCHAR wszPassword[] = L"Oj!7rT-x29q";

static BOOL OpenJob(DWORD dwJob, PDWORD pdwError)
{
    WCHAR wszName[128];
    HANDLE hJob;

    _snwprintf(wszName, ARRAYSIZE(wszName) - 1, L"%s, Job %lu", wszPrinter, dwJob);
    wszName[ARRAYSIZE(wszName) - 1] = 0;
    SetLastError(0xDEADBEEF);
    if (!OpenPrinterW(wszName, &hJob, NULL))
    {
        *pdwError = GetLastError();
        return FALSE;
    }
    ClosePrinter(hJob);
    *pdwError = ERROR_SUCCESS;
    return TRUE;
}

START_TEST(JobHandle)
{
    USER_INFO_1 UserInfo = { 0 };
    WCHAR wszFile[MAX_PATH];
    HANDLE hPrinter, hToken;
    DOC_INFO_1W DocInfo;
    DWORD dwJob, dwError;
    NET_API_STATUS Status;

    if (!OpenPrinterW((PWSTR)wszPrinter, &hPrinter, NULL))
    {
        skip("Printer is not installed (error %lu)\n", GetLastError());
        return;
    }

    GetTempPathW(MAX_PATH, wszFile);
    lstrcatW(wszFile, L"orosi-job-handle.prn");
    DocInfo.pDocName = (PWSTR)L"Orosi job handle test";
    DocInfo.pOutputFile = wszFile;
    DocInfo.pDatatype = (PWSTR)L"RAW";

    /* The job stays in the queue until EndDocPrinter */
    dwJob = StartDocPrinterW(hPrinter, 1, (PBYTE)&DocInfo);
    ok(dwJob != 0, "StartDocPrinterW failed with error %lu\n", GetLastError());
    if (!dwJob)
    {
        ClosePrinter(hPrinter);
        return;
    }

    ok(OpenJob(dwJob, &dwError), "the owner could not open its job: error %lu\n", dwError);

    UserInfo.usri1_name = (PWSTR)wszUser;
    UserInfo.usri1_password = (PWSTR)wszPassword;
    UserInfo.usri1_priv = USER_PRIV_USER;
    UserInfo.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    NetUserDel(NULL, wszUser);
    Status = NetUserAdd(NULL, 1, (LPBYTE)&UserInfo, NULL);
    if (Status != NERR_Success)
    {
        skip("Cannot create a second user (error %lu)\n", Status);
    }
    else
    {
        if (!LogonUserW(wszUser, L".", wszPassword, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &hToken))
        {
            skip("Cannot log the second user on (error %lu)\n", GetLastError());
        }
        else
        {
            ok(ImpersonateLoggedOnUser(hToken), "ImpersonateLoggedOnUser failed with error %lu\n", GetLastError());
            ok(!OpenJob(dwJob, &dwError), "another user opened the job\n");
            ok(dwError == ERROR_ACCESS_DENIED, "another user: error %lu, expected ERROR_ACCESS_DENIED\n", dwError);
            RevertToSelf();
            CloseHandle(hToken);
        }
        NetUserDel(NULL, wszUser);
    }

    ok(EndDocPrinter(hPrinter), "EndDocPrinter failed with error %lu\n", GetLastError());
    ClosePrinter(hPrinter);
    DeleteFileW(wszFile);
}
