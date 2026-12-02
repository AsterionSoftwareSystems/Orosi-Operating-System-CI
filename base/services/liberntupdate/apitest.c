/*
 * LiberNTUpdateSvc apitest rows.  Run elevated (High IL) on a target with
 * the service installed; without the service the rows are reported SKIP so
 * the standalone build remains useful before setup has staged the binary.
 *
 * Rows:
 *   SVC-1 fixed protocol and pipe name;
 *   SVC-2 request reaches the SYSTEM broker and returns a bounded response;
 *   SVC-3 an unknown package is rejected before any servicing mutation;
 *   SVC-8 a wrong trust certificate is rejected by the service pin.
 * A VM run with a signed fixture additionally checks the three verbs and the
 * journal's manifestSha256 field.
 */

#include "../../system/servicing/libservicing/libservicing.h"
#include "../../system/servicing/libservicing/update_service_protocol.h"
#include <stdio.h>
#include <string.h>
#include <wchar.h>

static int Call(const WCHAR *verb, LN_UPDATE_SERVICE_RESPONSE *response)
{
    LN_UPDATE_SERVICE_REQUEST request;
    HANDLE pipe;
    DWORD got = 0;

    memset(&request, 0, sizeof(request));
    request.protocol = LN_UPDATE_SERVICE_PROTOCOL;
    wcscpy(request.verb, verb);
    wcscpy(request.packageId, L"apitest-missing-package");
    wcscpy(request.version, L"0.0.0");
    pipe = CreateFileW(LN_UPDATE_SERVICE_PIPE, GENERIC_READ | GENERIC_WRITE,
                       0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (pipe == INVALID_HANDLE_VALUE)
        return (int)GetLastError();
    {
        DWORD mode = PIPE_READMODE_MESSAGE;

        if (!SetNamedPipeHandleState(pipe, &mode, NULL, NULL))
        {
            DWORD error = GetLastError();
            CloseHandle(pipe);
            return (int)error;
        }
    }
    if (!TransactNamedPipe(pipe, &request, sizeof(request), response,
                           sizeof(*response), &got, NULL))
    {
        DWORD error = GetLastError();
        CloseHandle(pipe);
        return (int)error;
    }
    CloseHandle(pipe);
    if (got != sizeof(*response) || response->protocol != LN_UPDATE_SERVICE_PROTOCOL)
        return ERROR_INVALID_DATA;
    return (int)response->error;
}

static int CallRaw(const LN_UPDATE_SERVICE_REQUEST *request,
                   LN_UPDATE_SERVICE_RESPONSE *response)
{
    HANDLE pipe;
    DWORD got = 0;

    pipe = CreateFileW(LN_UPDATE_SERVICE_PIPE, GENERIC_READ | GENERIC_WRITE,
                       0, NULL, OPEN_EXISTING,
                       FILE_ATTRIBUTE_NORMAL | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
                       NULL);
    if (pipe == INVALID_HANDLE_VALUE)
        return (int)GetLastError();
    {
        DWORD mode = PIPE_READMODE_MESSAGE;

        if (!SetNamedPipeHandleState(pipe, &mode, NULL, NULL))
        {
            DWORD error = GetLastError();
            CloseHandle(pipe);
            return (int)error;
        }
    }
    if (!TransactNamedPipe(pipe, (LPVOID)request, sizeof(*request), response,
                           sizeof(*response), &got, NULL))
    {
        DWORD error = GetLastError();
        CloseHandle(pipe);
        return (int)error;
    }
    CloseHandle(pipe);
    return got == sizeof(*response) ? (int)response->error : ERROR_INVALID_DATA;
}

static DWORD ReadTilJournal(BYTE **data, size_t *len)
{
    LN_TARGET target;
    WCHAR *path;
    DWORD error;

    *data = NULL;
    *len = 0;
    error = LnTargetOpen(&target, LnTargetOnline, NULL, FALSE);
    if (error)
        return error;
    path = LnTargetPath(&target, L"journal\\til-operations.jsonl");
    if (!path)
        return ERROR_NOT_ENOUGH_MEMORY;
    error = LnReadFileAll(path, data, len);
    free(path);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
        return ERROR_SUCCESS;
    return error;
}

static int WrongCertificateRow(void)
{
    LN_UPDATE_SERVICE_RESPONSE response;
    BYTE *before = NULL, *after = NULL, *delta = NULL;
    size_t beforeLen = 0, afterLen = 0, deltaLen;
    DWORD error;

    error = ReadTilJournal(&before, &beforeLen);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
    {
        printf("SVC-8 SKIP: online servicing target is not initialized\n");
        return 0;
    }
    if (error)
    {
        printf("SVC-8 FAIL: read journal before wrong-cert call returned 0x%08x\n",
               (unsigned)error);
        return 1;
    }
    error = (DWORD)Call(L"rollback", &response);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PIPE_BUSY)
    {
        printf("SVC-8 SKIP: LiberNTUpdateSvc is not installed or running\n");
        free(before);
        return 0;
    }
    if (error != LN_E_CERT_MISMATCH)
    {
        printf("SVC-8 FAIL: wrong-certificate rollback returned 0x%08x\n",
               (unsigned)error);
        free(before);
        return 1;
    }
    error = ReadTilJournal(&after, &afterLen);
    if (error || afterLen < beforeLen)
    {
        printf("SVC-8 FAIL: read journal after wrong-cert call returned 0x%08x\n",
               (unsigned)(error ? error : ERROR_INVALID_DATA));
        free(before);
        free(after);
        return 1;
    }
    deltaLen = afterLen - beforeLen;
    delta = (BYTE *)malloc(deltaLen + 1);
    if (!delta)
    {
        free(before);
        free(after);
        return 1;
    }
    memcpy(delta, after + beforeLen, deltaLen);
    delta[deltaLen] = 0;
    if (!strstr((const char *)delta, "\"phase\":\"verify-failed\"") ||
        strstr((const char *)delta, "\"phase\":\"requested\"") ||
        strstr((const char *)delta, "\"phase\":\"completed\""))
    {
        printf("SVC-8 FAIL: wrong-cert journal delta lacks verify-failed-only record\n");
        free(delta);
        free(before);
        free(after);
        return 1;
    }
    printf("SVC-8 PASS: rollback rejects wrong certificate; no requested/completed journal row\n");
    free(delta);
    free(before);
    free(after);
    return 0;
}

int wmain(int argc, WCHAR **argv)
{
    LN_UPDATE_SERVICE_RESPONSE response;
    int error;

    if (argc == 2 && !wcscmp(argv[1], L"wrongcert"))
        return WrongCertificateRow();
    if (argc != 1)
    {
        printf("usage: liberntupdate_service_apitest [wrongcert]\n");
        return 1;
    }

    printf("SVC-1 protocol=%u request=%u response=%u\n",
           LN_UPDATE_SERVICE_PROTOCOL,
           (unsigned)sizeof(LN_UPDATE_SERVICE_REQUEST),
           (unsigned)sizeof(LN_UPDATE_SERVICE_RESPONSE));
    if (sizeof(LN_UPDATE_SERVICE_REQUEST) == 0 ||
        sizeof(LN_UPDATE_SERVICE_RESPONSE) == 0)
        return 1;

    error = Call(L"confirm", &response);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PIPE_BUSY)
    {
        printf("SVC-2/SVC-3 SKIP: LiberNTUpdateSvc is not installed or running\n");
        return 0;
    }
    if (error != LN_E_NOT_FOUND)
    {
        printf("SVC-2/SVC-3 FAIL: missing fixture returned 0x%08x\n",
               (unsigned)error);
        return 1;
    }
    printf("SVC-2 PASS: bounded response for high-integrity client\n");
    printf("SVC-3 PASS: unknown package rejected before mutation\n");
    {
        LN_UPDATE_SERVICE_REQUEST bad;

        memset(&bad, 0, sizeof(bad));
        bad.protocol = LN_UPDATE_SERVICE_PROTOCOL;
        memset(bad.verb, 'A', sizeof(bad.verb));
        wcscpy(bad.packageId, L"valid-id");
        wcscpy(bad.version, L"1.0.0");
        error = CallRaw(&bad, &response);
        if (error != ERROR_INVALID_PARAMETER)
        {
            printf("SVC-4 FAIL: unterminated field returned 0x%08x\n", (unsigned)error);
            return 1;
        }
        printf("SVC-4 PASS: unterminated field rejected\n");

        memset(&bad, 0, sizeof(bad));
        bad.protocol = LN_UPDATE_SERVICE_PROTOCOL;
        wcscpy(bad.verb, L"confirm");
        wcscpy(bad.packageId, L"..");
        wcscpy(bad.version, L"1.0.0");
        error = CallRaw(&bad, &response);
        if (error != ERROR_INVALID_PARAMETER)
        {
            printf("SVC-5 FAIL: traversal id returned 0x%08x\n", (unsigned)error);
            return 1;
        }
        printf("SVC-5 PASS: traversal id rejected\n");

        memset(&bad, 0, sizeof(bad));
        bad.protocol = LN_UPDATE_SERVICE_PROTOCOL;
        wcscpy(bad.verb, L"confirm");
        memset(bad.packageId, 'A', sizeof(bad.packageId));
        wcscpy(bad.version, L"1.0.0");
        error = CallRaw(&bad, &response);
        if (error != ERROR_INVALID_PARAMETER)
        {
            printf("SVC-6 FAIL: unterminated package id returned 0x%08x\n", (unsigned)error);
            return 1;
        }
        printf("SVC-6 PASS: unterminated package id rejected\n");

        memset(&bad, 0, sizeof(bad));
        bad.protocol = LN_UPDATE_SERVICE_PROTOCOL;
        wcscpy(bad.verb, L"confirm");
        wcscpy(bad.packageId, L"valid-id");
        memset(bad.version, 'A', sizeof(bad.version));
        error = CallRaw(&bad, &response);
        if (error != ERROR_INVALID_PARAMETER)
        {
            printf("SVC-7 FAIL: unterminated version returned 0x%08x\n", (unsigned)error);
            return 1;
        }
        printf("SVC-7 PASS: unterminated version rejected\n");
    }
    printf("SVC-8 SKIP: run `liberntupdate_service_apitest wrongcert` with an isolated wrong certificate\n");
    printf("SVC-9 SKIP: fake-server pre-start and corrupted-store rollback require isolated fixture VM\n");
    return 0;
}
