/*
 * PROJECT:     LiberNT API Tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     A uiAccess image that reports how it was started
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <stdarg.h>
#include <stdlib.h>
#include <wchar.h>
#include <windef.h>
#include <winbase.h>
#include <strsafe.h>

LONG __stdcall NtCreateLowBoxToken(PHANDLE TokenHandle, HANDLE ExistingTokenHandle, DWORD DesiredAccess,
                                   PVOID ObjectAttributes, PSID PackageSid, DWORD CapabilityCount,
                                   PSID_AND_ATTRIBUTES Capabilities, DWORD HandleCount, HANDLE *Handles);

static
DWORD
TokenFacts(
    HANDLE hToken)
{
    BYTE Label[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE];
    DWORD Facts = 0, Value = 0, Size;

    if (GetTokenInformation(hToken, TokenUIAccess, &Value, sizeof(Value), &Size) && Value != 0)
        Facts |= 1;
    if (GetTokenInformation(hToken, TokenElevation, &Value, sizeof(Value), &Size) && Value != 0)
        Facts |= 2;
    if (GetTokenInformation(hToken, TokenIntegrityLevel, Label, sizeof(Label), &Size))
    {
        PSID Sid = ((PTOKEN_MANDATORY_LABEL)Label)->Label.Sid;
        DWORD Rid = *GetSidSubAuthority(Sid, *GetSidSubAuthorityCount(Sid) - 1);

        if (Rid > SECURITY_MANDATORY_MEDIUM_RID)
            Facts |= 4;
    }
    return Facts;
}

/* 'hold': report what the caller managed to plant into this process (exit 0 = nothing: no
 * DLL from the caller's directory, no caller variable, no caller PATH entry), then stay up
 * long enough for the caller to read this token. 'child': start a plain image and report
 * what its token kept of this one's grant (0 = nothing, as it must be). 'lowbox': make an
 * AppContainer token from this token - a sandbox never carries the grant. */
int
wmain(int argc, WCHAR **argv)
{
    STARTUPINFOW StartupInfo = { sizeof(StartupInfo) };
    PROCESS_INFORMATION ProcessInfo;
    WCHAR SystemDir[MAX_PATH], Cmd[MAX_PATH + 32], Path[4096];
    HANDLE hToken;
    DWORD Facts, ExitCode = 0;

    if (argc >= 2 && !wcscmp(argv[1], L"lowbox"))
    {
        SID_IDENTIFIER_AUTHORITY PackageAuthority = { SECURITY_APP_PACKAGE_AUTHORITY };
        PSID PackageSid = NULL;
        HANDLE hSelf = NULL, hLow = NULL;
        DWORD Value = 0, Size;
        LONG Status;

        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &hSelf))
            return 0x100;
        if (!AllocateAndInitializeSid(&PackageAuthority, 7, SECURITY_APP_PACKAGE_BASE_RID,
                                      1, 2, 3, 4, 5, 6, 0, &PackageSid))
        {
            CloseHandle(hSelf);
            return 0x100;
        }
        Status = NtCreateLowBoxToken(&hLow, hSelf, TOKEN_QUERY, NULL, PackageSid, 0, NULL, 0, NULL);
        FreeSid(PackageSid);
        CloseHandle(hSelf);
        if (Status < 0 || hLow == NULL)
            return 0x200;
        if (GetTokenInformation(hLow, TokenUIAccess, &Value, sizeof(Value), &Size) && Value != 0)
            ExitCode |= 1;
        Value = 0;
        if (!GetTokenInformation(hLow, TokenIsAppContainer, &Value, sizeof(Value), &Size) || Value == 0)
            ExitCode |= 4;
        CloseHandle(hLow);
        Sleep(3000);
        return (int)ExitCode;
    }

    if (argc >= 2 && !wcscmp(argv[1], L"child"))
    {
        if (!GetSystemDirectoryW(SystemDir, _countof(SystemDir)))
            return 0x100;
        StringCchPrintfW(Cmd, _countof(Cmd), L"\"%ls\\cmd.exe\" /c exit 0", SystemDir);
        if (!CreateProcessW(NULL, Cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &StartupInfo, &ProcessInfo))
            return 0x100 | GetLastError();
        if (!OpenProcessToken(ProcessInfo.hProcess, TOKEN_QUERY, &hToken))
            ExitCode = 0x100;
        else
        {
            Facts = TokenFacts(hToken);
            if (Facts & 1)
                ExitCode |= 1;
            if (Facts & 4)
                ExitCode |= 2;
            CloseHandle(hToken);
        }
        WaitForSingleObject(ProcessInfo.hProcess, 30000);
        CloseHandle(ProcessInfo.hThread);
        CloseHandle(ProcessInfo.hProcess);
        return (int)ExitCode;
    }

    if (LoadLibraryW(L"lntplant.dll") != NULL)
        ExitCode |= 2;
    if (GetEnvironmentVariableW(L"LNT_ELEVATION_TEST", NULL, 0) != 0)
        ExitCode |= 4;
    if (GetEnvironmentVariableW(L"PATH", Path, _countof(Path)) != 0 && wcsstr(Path, L"LntUIAPath") != NULL)
        ExitCode |= 8;

    Sleep(3000);
    return (int)ExitCode;
}
