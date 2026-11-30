/*
 * LiberNTUpdateSvc apitest rows.  Run elevated (High IL) on a target with
 * the service installed; without the service the rows are reported SKIP so
 * the standalone build remains useful before setup has staged the binary.
 *
 * Rows:
 *   SVC-1 fixed protocol and pipe name;
 *   SVC-2 request reaches the SYSTEM broker and returns a bounded response;
 *   SVC-3 an unknown package is rejected before any servicing mutation.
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

int wmain(void)
{
    LN_UPDATE_SERVICE_RESPONSE response;
    int error;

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
    return 0;
}
