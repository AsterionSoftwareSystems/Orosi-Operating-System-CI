/*
 * PROJECT:     LiberNT Update
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Minimal SYSTEM servicing broker (TIL proposal, option A)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * The service owns the SYSTEM boundary.  It does not implement TIL writes:
 * those remain in the TIL-facing servicing work.  It re-verifies the stored
 * signed package, invokes the existing libservicing operation, and records
 * the operation and manifest digest in a protected servicing journal.
 */

#include "../../system/servicing/libservicing/libservicing.h"
#include "../../system/servicing/libservicing/update_service_protocol.h"
#include <sddl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static SERVICE_STATUS_HANDLE g_statusHandle;
static HANDLE g_stopEvent;

#define LN_UPDATE_DEV_CERT_SHA256 \
    "36c2df8ffba094d94f7cb21501a49c1f8c174113ec903b6c8e9ac1069b27bea2"

static VOID LogServiceFailure(const WCHAR *stage, DWORD error)
{
    WCHAR text[256];

    _snwprintf(text, sizeof(text) / sizeof(text[0]) - 1,
               L"LiberNTUpdateSvc: %ls failed (%lu)\r\n", stage,
               (unsigned long)error);
    text[sizeof(text) / sizeof(text[0]) - 1] = 0;
    OutputDebugStringW(text);
}

static BOOL WaitPipeIo(HANDLE pipe, OVERLAPPED *ov, DWORD timeout, DWORD *bytes)
{
    HANDLE events[2] = { ov->hEvent, g_stopEvent };
    DWORD wait = WaitForMultipleObjects(2, events, FALSE, timeout);

    if (wait != WAIT_OBJECT_0)
    {
        DWORD ignored;
        CancelIoEx(pipe, ov);
        GetOverlappedResult(pipe, ov, &ignored, TRUE);
        return FALSE;
    }
    return GetOverlappedResult(pipe, ov, bytes, TRUE);
}

static VOID SetStatus(DWORD state, DWORD win32Error)
{
    SERVICE_STATUS s;

    memset(&s, 0, sizeof(s));
    s.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    s.dwCurrentState = state;
    s.dwControlsAccepted = (state == SERVICE_RUNNING) ? SERVICE_ACCEPT_STOP : 0;
    s.dwWin32ExitCode = win32Error;
    s.dwWaitHint = (state == SERVICE_START_PENDING) ? 5000 :
                   (state == SERVICE_STOP_PENDING) ? 15000 : 0;
    SetServiceStatus(g_statusHandle, &s);
}

static VOID WINAPI Control(DWORD code)
{
    if (code == SERVICE_CONTROL_STOP && g_stopEvent)
    {
        SetStatus(SERVICE_STOP_PENDING, ERROR_SUCCESS);
        SetEvent(g_stopEvent);
    }
}

static BOOL IsLocalSystem(DWORD *failureError)
{
    HANDLE token = NULL;
    TOKEN_USER *user = NULL;
    DWORD bytes = 0;
    BOOL result = FALSE;

    *failureError = ERROR_ACCESS_DENIED;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
    {
        *failureError = GetLastError();
        goto done;
    }
    GetTokenInformation(token, TokenUser, NULL, 0, &bytes);
    if (!bytes)
    {
        *failureError = GetLastError();
        goto done;
    }
    user = (TOKEN_USER *)malloc(bytes);
    if (!user || !GetTokenInformation(token, TokenUser, user, bytes, &bytes))
    {
        if (!user)
            *failureError = ERROR_NOT_ENOUGH_MEMORY;
        else
            *failureError = GetLastError();
        goto done;
    }
    result = IsWellKnownSid(user->User.Sid, WinLocalSystemSid);
    if (result)
        *failureError = ERROR_SUCCESS;
done:
    free(user);
    if (token)
        CloseHandle(token);
    return result;
}

/* Access to the pipe is necessary but not sufficient: a low/medium IL
 * administrator must not be able to ask a SYSTEM service to change servicing
 * state.  Check the impersonated client token, then revert before doing work.
 */
static BOOL ClientIsHighIntegrity(HANDLE pipe)
{
    HANDLE token = NULL;
    BYTE *buf = NULL;
    DWORD bytes = 0;
    TOKEN_MANDATORY_LABEL *label;
    TOKEN_ELEVATION_TYPE elevationType;
    BOOL result = FALSE;

    if (!ImpersonateNamedPipeClient(pipe))
        return FALSE;
    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token))
        goto done;
    if (GetTokenInformation(token, TokenElevationType, &elevationType,
                            sizeof(elevationType), &bytes) &&
        elevationType == TokenElevationTypeLimited)
        goto done;
    if (IsTokenRestricted(token))
        goto done;
    GetTokenInformation(token, TokenIntegrityLevel, NULL, 0, &bytes);
    if (!bytes)
        goto done;
    buf = (BYTE *)malloc(bytes);
    if (!buf || !GetTokenInformation(token, TokenIntegrityLevel, buf, bytes, &bytes))
        goto done;
    label = (TOKEN_MANDATORY_LABEL *)buf;
    if (GetSidSubAuthorityCount(label->Label.Sid) &&
        *GetSidSubAuthority(label->Label.Sid,
                            *GetSidSubAuthorityCount(label->Label.Sid) - 1) >=
        SECURITY_MANDATORY_HIGH_RID)
        result = TRUE;
done:
    if (token)
        CloseHandle(token);
    free(buf);
    if (!RevertToSelf())
        ExitProcess(ERROR_ACCESS_DENIED);
    return result;
}

static BOOL SafeField(const WCHAR *s)
{
    size_t n;

    if (!s || !s[0])
        return FALSE;
    n = wcslen(s);
    if (!n || n > 64 ||
        !((s[0] >= L'a' && s[0] <= L'z') || (s[0] >= L'A' && s[0] <= L'Z') ||
          (s[0] >= L'0' && s[0] <= L'9')))
        return FALSE;
    while (*s)
    {
        if (!((*s >= L'a' && *s <= L'z') || (*s >= L'A' && *s <= L'Z') ||
              (*s >= L'0' && *s <= L'9') || *s == L'.' || *s == L'_' || *s == L'-'))
            return FALSE;
        s++;
    }
    return TRUE;
}

static BOOL RequestFieldsTerminated(const LN_UPDATE_SERVICE_REQUEST *req)
{
    return wmemchr(req->verb, 0, LN_UPDATE_SERVICE_VERB_MAX) != NULL &&
           wmemchr(req->packageId, 0, LN_UPDATE_SERVICE_ID_MAX) != NULL &&
           wmemchr(req->version, 0, LN_UPDATE_SERVICE_ID_MAX) != NULL;
}

static DWORD AppendTilJournal(const LN_TARGET *target, const LN_UPDATE_SERVICE_REQUEST *req,
                              const char *manifest, const char *phase, DWORD error)
{
    WCHAR *path;
    WCHAR *journalDir;
    HANDLE file;
    char id[65], ver[65], verb[33];
    char line[512];
    int n;
    DWORD written;
    DWORD journalError;

    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, req->packageId, -1,
                             id, sizeof(id), NULL, NULL) ||
        !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, req->version, -1,
                             ver, sizeof(ver), NULL, NULL) ||
        !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, req->verb, -1,
                             verb, sizeof(verb), NULL, NULL))
        return ERROR_NO_UNICODE_TRANSLATION;
    journalDir = LnTargetPath(target, L"journal");
    if (!journalDir)
        return ERROR_NOT_ENOUGH_MEMORY;
    journalError = LnEnsureDir(journalDir);
    free(journalDir);
    if (journalError)
        return journalError;
    path = LnTargetPath(target, L"journal\\til-operations.jsonl");
    if (!path)
        return ERROR_NOT_ENOUGH_MEMORY;
    file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                       NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    free(path);
    if (file == INVALID_HANDLE_VALUE)
        return GetLastError();
    n = _snprintf(line, sizeof(line),
                  "{\"verb\":\"%s\",\"id\":\"%s\",\"version\":\"%s\","
                  "\"manifestSha256\":\"%s\",\"phase\":\"%s\",\"error\":%lu}\n",
                  verb, id, ver, manifest && manifest[0] ? manifest : "",
                  phase, (unsigned long)error);
    if (n < 0 || (size_t)n >= sizeof(line))
    {
        CloseHandle(file);
        return ERROR_INSUFFICIENT_BUFFER;
    }
    if (!WriteFile(file, line, (DWORD)n, &written, NULL) || written != (DWORD)n ||
        !FlushFileBuffers(file))
    {
        DWORD e = GetLastError();
        CloseHandle(file);
        return e ? e : ERROR_WRITE_FAULT;
    }
    CloseHandle(file);
    return ERROR_SUCCESS;
}

static DWORD HandleRequest(const LN_UPDATE_SERVICE_REQUEST *req,
                           LN_UPDATE_SERVICE_RESPONSE *resp)
{
    LN_TARGET target;
    LN_MANIFEST manifest;
    char id[65], ver[65];
    DWORD error;
    char tx[65];
    const char *journalManifest = "";

    memset(resp, 0, sizeof(*resp));
    resp->protocol = LN_UPDATE_SERVICE_PROTOCOL;
    wcsncpy(resp->operation, req->verb,
            sizeof(resp->operation) / sizeof(resp->operation[0]) - 1);
    if (req->protocol != LN_UPDATE_SERVICE_PROTOCOL ||
        !SafeField(req->packageId) || !SafeField(req->version))
        return ERROR_INVALID_PARAMETER;
    if (wcscmp(req->verb, L"confirm") && wcscmp(req->verb, L"rollback") &&
        wcscmp(req->verb, L"remove-package"))
        return ERROR_INVALID_FUNCTION;
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, req->packageId, -1,
                             id, sizeof(id), NULL, NULL) ||
        !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, req->version, -1,
                             ver, sizeof(ver), NULL, NULL))
        return ERROR_NO_UNICODE_TRANSLATION;
    error = LnTargetOpen(&target, LnTargetOnline, NULL, FALSE);
    if (error)
        return error;
    memset(&manifest, 0, sizeof(manifest));
    error = LnServicingVerifyStoredPinned(&target, id, ver,
                                          LN_UPDATE_DEV_CERT_SHA256, &manifest);
    if (error && !wcscmp(req->verb, L"confirm"))
    {
        LnManifestFree(&manifest);
        return error;
    }
    if (!error)
    {
        journalManifest = manifest.manifestSha256;
        strcpy(resp->manifestSha256, journalManifest);
    }
    else if (AppendTilJournal(&target, req, "", "verify-failed", error))
    {
        LnManifestFree(&manifest);
        return ERROR_WRITE_FAULT;
    }
    if (error == LN_E_CERT_MISMATCH)
    {
        /* Recovery may use the by-name path for damaged package data, but
         * never when the root of trust itself is wrong. */
        LnManifestFree(&manifest);
        return error;
    }
    if (AppendTilJournal(&target, req, journalManifest, "requested", error))
    {
        LnManifestFree(&manifest);
        return ERROR_WRITE_FAULT;
    }
    if (!error)
    {
        if (!wcscmp(req->verb, L"confirm"))
            error = LnServicingConfirmHealthVerified(&target, &manifest);
        else if (!wcscmp(req->verb, L"rollback"))
        {
            error = LnServicingRollbackVerified(&target, &manifest, tx);
            if (!error)
                strcpy(resp->transaction, tx);
        }
        else
            error = LnServicingRemovePackageVerified(&target, &manifest);
    }
    else if (!wcscmp(req->verb, L"rollback"))
    {
        error = LnServicingRollback(&target, id, ver, tx);
        if (!error)
            strcpy(resp->transaction, tx);
    }
    else
        error = LnServicingRemovePackage(&target, id, ver);
    {
        DWORD journalError = AppendTilJournal(&target, req, journalManifest,
                                              "completed", error);
        if (!error && journalError)
            error = journalError;
    }
    LnManifestFree(&manifest);
    return error;
}

static HANDLE MakePipe(VOID)
{
    SECURITY_ATTRIBUTES sa;
    PSECURITY_DESCRIPTOR sd = NULL;
    HANDLE pipe;

    memset(&sa, 0, sizeof(sa));
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:P(A;;GA;;;SY)(A;;GA;;;BA)", SDDL_REVISION_1, &sd, NULL))
    {
        LogServiceFailure(L"ConvertStringSecurityDescriptor", GetLastError());
        return INVALID_HANDLE_VALUE;
    }
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = sd;
    pipe = CreateNamedPipeW(LN_UPDATE_SERVICE_PIPE,
                            PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE | FILE_FLAG_OVERLAPPED,
                            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT |
                                PIPE_REJECT_REMOTE_CLIENTS,
                            1, sizeof(LN_UPDATE_SERVICE_RESPONSE),
                            sizeof(LN_UPDATE_SERVICE_REQUEST), 0, &sa);
    if (pipe == INVALID_HANDLE_VALUE)
    {
        DWORD error = GetLastError();
        LogServiceFailure(L"CreateNamedPipe", error);
        LocalFree(sd);
        SetLastError(error);
        return INVALID_HANDLE_VALUE;
    }
    LocalFree(sd);
    return pipe;
}

static DWORD Serve(VOID)
{
    HANDLE pipe = MakePipe();
    OVERLAPPED ov;
    DWORD serviceError = ERROR_SUCCESS;

    if (pipe == INVALID_HANDLE_VALUE)
    {
        LogServiceFailure(L"MakePipe", GetLastError());
        return GetLastError();
    }
    memset(&ov, 0, sizeof(ov));
    ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!ov.hEvent)
    {
        serviceError = GetLastError();
        LogServiceFailure(L"CreateEvent(Serve)", serviceError);
        CloseHandle(pipe);
        return serviceError;
    }
    /* Keep this first instance alive across requests.  Disconnecting a client
     * does not release the pipe name, so a user cannot squat between clients. */
    for (;;)
    {
        LN_UPDATE_SERVICE_REQUEST req;
        LN_UPDATE_SERVICE_RESPONSE resp;
        DWORD got, sent;
        BOOL connected;

        ResetEvent(ov.hEvent);
        connected = ConnectNamedPipe(pipe, &ov);
        if (!connected)
        {
            DWORD e = GetLastError();
            if (e == ERROR_PIPE_CONNECTED)
                connected = TRUE;
            else if (e == ERROR_IO_PENDING)
                connected = WaitPipeIo(pipe, &ov, INFINITE, &got);
        }
        if (!connected)
        {
            if (WaitForSingleObject(g_stopEvent, 0) == WAIT_OBJECT_0)
            {
                serviceError = ERROR_SUCCESS;
                break;
            }
            /* A client may connect and close before the overlapped connect
             * completes (ERROR_NO_DATA). Reset the instance and keep listening. */
            DisconnectNamedPipe(pipe);
            Sleep(100);
            continue;
        }
        memset(&req, 0, sizeof(req));
        memset(&resp, 0, sizeof(resp));
        ResetEvent(ov.hEvent);
        connected = ReadFile(pipe, &req, sizeof(req), &got, &ov);
        if (!connected && GetLastError() == ERROR_IO_PENDING)
            connected = WaitPipeIo(pipe, &ov, 10000, &got);
        if (!connected || got != sizeof(req))
        {
            /* Do not write a response to a client that timed out while
             * holding the connection open; this keeps stop bounded too. */
            DisconnectNamedPipe(pipe);
            if (WaitForSingleObject(g_stopEvent, 0) == WAIT_OBJECT_0)
                break;
            continue;
        }
        if (!RequestFieldsTerminated(&req))
            resp.error = ERROR_INVALID_PARAMETER;
        else if (!ClientIsHighIntegrity(pipe))
            resp.error = ERROR_ACCESS_DENIED;
        else
            resp.error = HandleRequest(&req, &resp);
        resp.protocol = LN_UPDATE_SERVICE_PROTOCOL;
        ResetEvent(ov.hEvent);
        connected = WriteFile(pipe, &resp, sizeof(resp), &sent, &ov);
        if (!connected && GetLastError() == ERROR_IO_PENDING)
            connected = WaitPipeIo(pipe, &ov, 10000, &sent);
        DisconnectNamedPipe(pipe);
        if (WaitForSingleObject(g_stopEvent, 0) == WAIT_OBJECT_0)
            break;
    }
    CloseHandle(ov.hEvent);
    CloseHandle(pipe);
    return serviceError;
}

/* inbox.cpp: in-box trusted image list rows (TIL-SERVICING-PROPOSAL section 5) */
DWORD LnApplyTilInbox(void);

static VOID WINAPI ServiceMain(DWORD argc, LPWSTR *argv)
{
    DWORD systemError;

    (void)argc;
    (void)argv;
    g_statusHandle = RegisterServiceCtrlHandlerW(L"LiberNTUpdateSvc", Control);
    if (!g_statusHandle)
    {
        LogServiceFailure(L"RegisterServiceCtrlHandler", GetLastError());
        return;
    }
    SetStatus(SERVICE_START_PENDING, 0);
    if (!IsLocalSystem(&systemError))
    {
        LogServiceFailure(L"IsLocalSystem", systemError);
        SetStatus(SERVICE_STOPPED, ERROR_ACCESS_DENIED);
        return;
    }
    g_stopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!g_stopEvent)
    {
        LogServiceFailure(L"CreateEvent(ServiceMain)", GetLastError());
        SetStatus(SERVICE_STOPPED, GetLastError());
        return;
    }
    SetStatus(SERVICE_RUNNING, 0);
    {
        DWORD inboxError = LnApplyTilInbox();
        DWORD error;

        if (inboxError)
            LogServiceFailure(L"LnApplyTilInbox", inboxError);
        error = Serve();

        if (WaitForSingleObject(g_stopEvent, 0) == WAIT_OBJECT_0)
            error = ERROR_SUCCESS;
        if (error)
            LogServiceFailure(L"Serve", error);
        CloseHandle(g_stopEvent);
        g_stopEvent = NULL;
        SetStatus(SERVICE_STOPPED, error);
        return;
    }
}

int wmain(void)
{
    SERVICE_TABLE_ENTRYW table[] = {
        { L"LiberNTUpdateSvc", ServiceMain },
        { NULL, NULL }
    };
    return StartServiceCtrlDispatcherW(table) ? 0 : (int)GetLastError();
}
