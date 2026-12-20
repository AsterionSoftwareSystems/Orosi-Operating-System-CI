/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Launch a command with a Low integrity token and report the child's integrity level
 * COPYRIGHT:   Copyright 2026 Leeway Open Software <281492504+LeewayOpenSoftware@users.noreply.github.com>
 */

#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

static PWSTR
GetChildCommandLine(VOID)
{
    PCWSTR source = GetCommandLineW();
    PWSTR commandLine;
    SIZE_T size;

    if (*source == L'"')
    {
        ++source;
        while (*source && *source != L'"')
            ++source;
        if (*source)
            ++source;
    }
    else
    {
        while (*source && *source > L' ')
            ++source;
    }

    while (*source && *source <= L' ')
        ++source;
    if (!*source)
        return NULL;

    size = (wcslen(source) + 1) * sizeof(WCHAR);
    commandLine = HeapAlloc(GetProcessHeap(), 0, size);
    if (commandLine)
        memcpy(commandLine, source, size);
    return commandLine;
}

static BOOL
QueryIntegrityRid(HANDLE process, PDWORD integrityRid)
{
    HANDLE token = NULL;
    PTOKEN_MANDATORY_LABEL label = NULL;
    DWORD size = 0;
    BOOL result = FALSE;
    PUCHAR count;

    if (!OpenProcessToken(process, TOKEN_QUERY, &token))
        goto Cleanup;

    GetTokenInformation(token, TokenIntegrityLevel, NULL, 0, &size);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        goto Cleanup;

    label = HeapAlloc(GetProcessHeap(), 0, size);
    if (!label || !GetTokenInformation(token, TokenIntegrityLevel, label, size, &size))
        goto Cleanup;

    count = GetSidSubAuthorityCount(label->Label.Sid);
    if (!count || !*count)
    {
        SetLastError(ERROR_INVALID_SID);
        goto Cleanup;
    }

    *integrityRid = *GetSidSubAuthority(label->Label.Sid, *count - 1);
    result = TRUE;

Cleanup:
    if (label)
        HeapFree(GetProcessHeap(), 0, label);
    if (token)
        CloseHandle(token);
    return result;
}

int wmain(int argc, wchar_t **argv)
{
    SID_IDENTIFIER_AUTHORITY authority = SECURITY_MANDATORY_LABEL_AUTHORITY;
    STARTUPINFOW startupInfo;
    PROCESS_INFORMATION processInfo;
    TOKEN_MANDATORY_LABEL label;
    HANDLE processToken = NULL;
    HANDLE lowToken = NULL;
    PSID lowSid = NULL;
    PWSTR commandLine = NULL;
    DWORD creationFlags = CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT;
    DWORD integrityRid;
    DWORD exitCode = 1;
    DWORD error;
    BOOL created = FALSE;

    UNREFERENCED_PARAMETER(argv);

    if (argc < 2)
    {
        fwprintf(stderr, L"usage: lowilrun <command> [arguments]\n");
        return 2;
    }

    ZeroMemory(&startupInfo, sizeof(startupInfo));
    ZeroMemory(&processInfo, sizeof(processInfo));
    startupInfo.cb = sizeof(startupInfo);
    commandLine = GetChildCommandLine();
    if (!commandLine)
    {
        fwprintf(stderr, L"lowilrun: cannot copy the child command line\n");
        goto Cleanup;
    }

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &processToken))
    {
        fwprintf(stderr, L"lowilrun: OpenProcessToken failed: %lu\n", GetLastError());
        goto Cleanup;
    }

    if (!DuplicateTokenEx(processToken,
                          TOKEN_ALL_ACCESS,
                          NULL,
                          SecurityImpersonation,
                          TokenPrimary,
                          &lowToken))
    {
        fwprintf(stderr, L"lowilrun: DuplicateTokenEx failed: %lu\n", GetLastError());
        goto Cleanup;
    }

    if (!AllocateAndInitializeSid(&authority,
                                  1,
                                  SECURITY_MANDATORY_LOW_RID,
                                  0,
                                  0,
                                  0,
                                  0,
                                  0,
                                  0,
                                  0,
                                  &lowSid))
    {
        fwprintf(stderr, L"lowilrun: AllocateAndInitializeSid failed: %lu\n", GetLastError());
        goto Cleanup;
    }

    label.Label.Attributes = SE_GROUP_INTEGRITY;
    label.Label.Sid = lowSid;
    if (!SetTokenInformation(lowToken,
                             TokenIntegrityLevel,
                             &label,
                             sizeof(label) + GetLengthSid(lowSid)))
    {
        fwprintf(stderr, L"lowilrun: SetTokenInformation failed: %lu\n", GetLastError());
        goto Cleanup;
    }

    created = CreateProcessAsUserW(lowToken,
                                   NULL,
                                   commandLine,
                                   NULL,
                                   NULL,
                                   FALSE,
                                   creationFlags,
                                   NULL,
                                   NULL,
                                   &startupInfo,
                                   &processInfo);
    if (!created && GetLastError() == ERROR_PRIVILEGE_NOT_HELD)
    {
        HeapFree(GetProcessHeap(), 0, commandLine);
        commandLine = GetChildCommandLine();
        if (!commandLine)
        {
            fwprintf(stderr, L"lowilrun: cannot restore the child command line\n");
            goto Cleanup;
        }
        created = CreateProcessWithTokenW(lowToken,
                                          0,
                                          NULL,
                                          commandLine,
                                          creationFlags,
                                          NULL,
                                          NULL,
                                          &startupInfo,
                                          &processInfo);
    }
    if (!created)
    {
        fwprintf(stderr, L"lowilrun: child creation failed: %lu\n", GetLastError());
        goto Cleanup;
    }

    if (!QueryIntegrityRid(processInfo.hProcess, &integrityRid))
    {
        error = GetLastError();
        TerminateProcess(processInfo.hProcess, error);
        fwprintf(stderr, L"lowilrun: querying the child token failed: %lu\n", error);
        goto Cleanup;
    }

    wprintf(L"child IL: S-1-16-%lu%s\n",
            integrityRid,
            integrityRid == SECURITY_MANDATORY_LOW_RID ? L" (Low)" : L" (unexpected)");
    fflush(stdout);
    if (integrityRid != SECURITY_MANDATORY_LOW_RID)
    {
        TerminateProcess(processInfo.hProcess, ERROR_ACCESS_DENIED);
        goto Cleanup;
    }

    if (ResumeThread(processInfo.hThread) == (DWORD)-1)
    {
        error = GetLastError();
        TerminateProcess(processInfo.hProcess, error);
        fwprintf(stderr, L"lowilrun: ResumeThread failed: %lu\n", error);
        goto Cleanup;
    }

    if (WaitForSingleObject(processInfo.hProcess, INFINITE) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(processInfo.hProcess, &exitCode))
    {
        fwprintf(stderr, L"lowilrun: waiting for the child failed: %lu\n", GetLastError());
        exitCode = 1;
    }

Cleanup:
    if (processInfo.hThread)
        CloseHandle(processInfo.hThread);
    if (processInfo.hProcess)
        CloseHandle(processInfo.hProcess);
    if (lowSid)
        FreeSid(lowSid);
    if (lowToken)
        CloseHandle(lowToken);
    if (processToken)
        CloseHandle(processToken);
    if (commandLine)
        HeapFree(GetProcessHeap(), 0, commandLine);
    return (int)exitCode;
}
