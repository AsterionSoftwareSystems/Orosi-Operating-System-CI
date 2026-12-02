/*
 * PROJECT:     LiberNT Update
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     The admin CLI client for LiberNTUpdateSvc
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "service_client.h"
#include <string.h>
#include <wchar.h>

static BOOL ServerIsLocalSystem(HANDLE pipe)
{
    ULONG pid;
    HANDLE process = NULL, token = NULL;
    BYTE *buf = NULL;
    DWORD bytes = 0;
    TOKEN_USER *user;
    SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
    PSID system = NULL;
    BOOL ok = FALSE;

    if (!GetNamedPipeServerProcessId(pipe, &pid))
        return FALSE;
    process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process || !OpenProcessToken(process, TOKEN_QUERY, &token))
        goto done;
    GetTokenInformation(token, TokenUser, NULL, 0, &bytes);
    if (!bytes || !(buf = (BYTE *)malloc(bytes)) ||
        !GetTokenInformation(token, TokenUser, buf, bytes, &bytes) ||
        !AllocateAndInitializeSid(&nt, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0,
                                  0, 0, 0, 0, &system))
        goto done;
    user = (TOKEN_USER *)buf;
    ok = EqualSid(user->User.Sid, system);
done:
    if (system)
        FreeSid(system);
    free(buf);
    if (token)
        CloseHandle(token);
    if (process)
        CloseHandle(process);
    return ok;
}

static BOOL ServerIsUpdateService(HANDLE pipe)
{
    ULONG pipePid, servicePid;
    SC_HANDLE scm = NULL, service = NULL;
    SERVICE_STATUS_PROCESS status;
    DWORD bytes;
    BOOL ok = FALSE;

    if (!GetNamedPipeServerProcessId(pipe, &pipePid))
        return FALSE;
    scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm)
        return FALSE;
    service = OpenServiceW(scm, L"LiberNTUpdateSvc", SERVICE_QUERY_STATUS);
    if (service && QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO,
                                        (LPBYTE)&status, sizeof(status), &bytes))
    {
        servicePid = status.dwProcessId;
        ok = servicePid != 0 && pipePid == servicePid;
    }
    if (service)
        CloseServiceHandle(service);
    CloseServiceHandle(scm);
    return ok;
}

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
                       0, NULL, OPEN_EXISTING,
                       FILE_ATTRIBUTE_NORMAL | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
                       NULL);
    if (pipe == INVALID_HANDLE_VALUE)
        return GetLastError();
    if (!ServerIsLocalSystem(pipe) || !ServerIsUpdateService(pipe))
    {
        CloseHandle(pipe);
        return ERROR_ACCESS_DENIED;
    }
    {
        DWORD mode = PIPE_READMODE_MESSAGE;

        if (!SetNamedPipeHandleState(pipe, &mode, NULL, NULL))
        {
            DWORD error = GetLastError();
            CloseHandle(pipe);
            return error;
        }
    }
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
