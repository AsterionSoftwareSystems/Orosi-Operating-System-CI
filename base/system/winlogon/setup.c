/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Winlogon
 * FILE:            base/system/winlogon/setup.c
 * PURPOSE:         Setup support functions
 * PROGRAMMERS:     Eric Kohl
 */

/* INCLUDES *****************************************************************/

#include "winlogon.h"

/* FUNCTIONS ****************************************************************/

DWORD
GetSetupType(VOID)
{
    DWORD dwError;
    HKEY hKey;
    DWORD dwType;
    DWORD dwSize;
    DWORD dwSetupType;

    TRACE("GetSetupType()\n");

    /* Open key */
    dwError = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                            L"SYSTEM\\Setup",
                            0,
                            KEY_QUERY_VALUE,
                            &hKey);
    if (dwError != ERROR_SUCCESS)
        return 0;

    /* Read key */
    dwSize = sizeof(DWORD);
    dwError = RegQueryValueExW(hKey,
                               L"SetupType",
                               NULL,
                               &dwType,
                               (LPBYTE)&dwSetupType,
                               &dwSize);

    /* Close key, and check if returned values are correct */
    RegCloseKey(hKey);
    if (dwError != ERROR_SUCCESS || dwType != REG_DWORD || dwSize != sizeof(DWORD))
        return 0;

    TRACE("GetSetupType() returns %lu\n", dwSetupType);
    return dwSetupType;
}


static
DWORD
WINAPI
RunSetupThreadProc(
    IN LPVOID lpParameter)
{
    PROCESS_INFORMATION ProcessInformation;
    STARTUPINFOW StartupInfo;
    WCHAR Shell[MAX_PATH];
    WCHAR CommandLine[MAX_PATH];
    BOOL Result;
    DWORD dwError;
    HKEY hKey;
    DWORD dwType;
    DWORD dwSize;
    DWORD dwExitCode;

    TRACE("RunSetup() called\n");

    /* Open key */
    dwError = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                            L"SYSTEM\\Setup",
                            0,
                            KEY_QUERY_VALUE,
                            &hKey);
    if (dwError != ERROR_SUCCESS)
        return FALSE;

    /* Read key */
    dwSize = sizeof(Shell);
    dwError = RegQueryValueExW(hKey,
                               L"CmdLine",
                               NULL,
                               &dwType,
                               (LPBYTE)Shell,
                               &dwSize);
    RegCloseKey(hKey);
    if (dwError != ERROR_SUCCESS)
        return FALSE;

    /* Finish string */
    Shell[dwSize / sizeof(WCHAR)] = UNICODE_NULL;

    /* Expand string (if applicable) */
    if (dwType == REG_EXPAND_SZ)
        ExpandEnvironmentStringsW(Shell, CommandLine, ARRAYSIZE(CommandLine));
    else if (dwType == REG_SZ)
        wcscpy(CommandLine, Shell);
    else
        return FALSE;

    TRACE("Should run '%s' now\n", debugstr_w(CommandLine));

    SwitchDesktop(WLSession->ApplicationDesktop);

    /* Start process */
    StartupInfo.cb = sizeof(StartupInfo);
    StartupInfo.lpReserved = NULL;
    StartupInfo.lpDesktop = L"WinSta0\\Default";
    StartupInfo.lpTitle = NULL;
    StartupInfo.dwFlags = 0;
    StartupInfo.cbReserved2 = 0;
    StartupInfo.lpReserved2 = 0;

    Result = CreateProcessW(NULL,
                            CommandLine,
                            NULL,
                            NULL,
                            FALSE,
                            DETACHED_PROCESS,
                            NULL,
                            NULL,
                            &StartupInfo,
                            &ProcessInformation);
    if (!Result)
    {
        TRACE("Failed to run setup process\n");
        SwitchDesktop(WLSession->WinlogonDesktop);
        return FALSE;
    }

    /* Wait for process termination */
    WaitForSingleObject(ProcessInformation.hProcess, INFINITE);

    GetExitCodeProcess(ProcessInformation.hProcess, &dwExitCode);

    /* Close handles */
    CloseHandle(ProcessInformation.hThread);
    CloseHandle(ProcessInformation.hProcess);

    // SwitchDesktop(WLSession->WinlogonDesktop);

    if (GetSetupType() == 0)
        PostMessageW(WLSession->SASWindow, WL_WM_SETUP_DONE, 0, 0);

    TRACE ("RunSetup() done\n");

    return TRUE;
}


BOOL
RunSetup(VOID)
{
    HANDLE hThread;

    hThread = CreateThread(NULL,
                           0,
                           RunSetupThreadProc,
                           NULL,
                           0,
                           NULL);
    if (hThread != NULL)
        CloseHandle(hThread);

    return hThread != NULL;
}


/*
 * Retire the preinstall setup account from a SYSTEM context before logon, when a
 * first-boot retirement could not finish (marker SYSTEM\Setup\SetupAccountRetirePending,
 * written only by msoobe). winlogon runs as LocalSystem with a full token, so the SAM
 * work succeeds even when EnableLUA would filter the interactive user's token. This is a
 * launcher only: it never reads a command line from the registry, never touches the
 * marker (msoobe clears it on success), and ALWAYS returns to the normal logon path -
 * on a launch failure, crash, timeout or error exit alike - so a retry can never leave
 * the machine stuck before logon. The caller gates this on GetSetupType()==0, so a real
 * setup boot never runs it; on a fresh install and a preinstall boot the marker is
 * absent, so it does nothing there either.
 */
VOID
WlRunSetupAccountRetire(VOID)
{
    HKEY hKey;
    DWORD Pending = 0, Type = 0, Size = sizeof(Pending), Error;
    WCHAR SystemDir[MAX_PATH];
    WCHAR CommandLine[MAX_PATH + 32];
    STARTUPINFOW StartupInfo;
    PROCESS_INFORMATION ProcessInfo;
    UINT Len;

    /* Presence check only: the marker is the sole trigger. */
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\Setup", 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
        return;
    Error = RegQueryValueExW(hKey, L"SetupAccountRetirePending", NULL, &Type, (LPBYTE)&Pending, &Size);
    RegCloseKey(hKey);
    if (Error != ERROR_SUCCESS || Type != REG_DWORD || Pending == 0)
        return;

    /* Build the path ourselves; never take a command line from the registry. */
    Len = GetSystemDirectoryW(SystemDir, ARRAYSIZE(SystemDir));
    if (Len == 0 || Len >= ARRAYSIZE(SystemDir))
        return;
    if (FAILED(StringCchPrintfW(CommandLine, ARRAYSIZE(CommandLine),
                                L"\"%s\\oobe\\msoobe.exe\" /retire", SystemDir)))
        return;

    ZeroMemory(&StartupInfo, sizeof(StartupInfo));
    StartupInfo.cb = sizeof(StartupInfo);
    if (!CreateProcessW(NULL, CommandLine, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                        NULL, NULL, &StartupInfo, &ProcessInfo))
    {
        WARN("WL: setup-account retire launch failed (%lu); logon continues, marker kept\n", GetLastError());
        return;
    }

    /* Bounded wait, then continue to logon no matter the outcome. Never TerminateProcess
       it - a mid-SAM-write kill is worse than letting it finish on its own. */
    (VOID)WaitForSingleObject(ProcessInfo.hProcess, 120 * 1000);
    CloseHandle(ProcessInfo.hThread);
    CloseHandle(ProcessInfo.hProcess);
}

/* Stale once setup is over: its only reader is syssetup IsUpgradeSession during the session. Caller gates on GetSetupType()==0. */
VOID
WlClearStaleUpgradeMarker(VOID)
{
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\Setup", 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS)
        return;
    RegDeleteValueW(hKey, L"OrosiUpgradeSetupSession");
    RegCloseKey(hKey);
}

/* EOF */
