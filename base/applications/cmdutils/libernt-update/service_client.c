/*
 * PROJECT:     LiberNT Update
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     The admin CLI client for LiberNTUpdateSvc
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "service_client.h"
#include <string.h>
#include <wchar.h>

DWORD LnUpdateServiceCall(const WCHAR *verb, const WCHAR *packageId,
                          const WCHAR *version, LN_UPDATE_SERVICE_RESPONSE *response)
{
    LN_UPDATE_SERVICE_REQUEST request;
    HANDLE pipe;
    DWORD read = 0;

    if (!verb || !packageId || !version || !response ||
        wcslen(verb) >= LN_UPDATE_SERVICE_VERB_MAX ||
        wcslen(packageId) >= LN_UPDATE_SERVICE_ID_MAX ||
        wcslen(version) >= LN_UPDATE_SERVICE_ID_MAX)
        return ERROR_INVALID_PARAMETER;
    memset(&request, 0, sizeof(request));
    request.protocol = LN_UPDATE_SERVICE_PROTOCOL;
    wcscpy(request.verb, verb);
    wcscpy(request.packageId, packageId);
    wcscpy(request.version, version);
    memset(response, 0, sizeof(*response));
    pipe = CreateFileW(LN_UPDATE_SERVICE_PIPE, GENERIC_READ | GENERIC_WRITE,
                       0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (pipe == INVALID_HANDLE_VALUE)
        return GetLastError();
    if (!TransactNamedPipe(pipe, &request, sizeof(request), response,
                           sizeof(*response), &read, NULL))
    {
        DWORD error = GetLastError();
        CloseHandle(pipe);
        return error;
    }
    CloseHandle(pipe);
    if (read != sizeof(*response) || response->protocol != LN_UPDATE_SERVICE_PROTOCOL)
        return ERROR_INVALID_DATA;
    return response->error;
}
