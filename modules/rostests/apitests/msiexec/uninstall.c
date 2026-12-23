/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     The question msiexec /x asks when no interface level is given
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>
#include <windows.h>
#include <msi.h>
#include <strsafe.h>

#define UNKNOWN_PRODUCT L"{11111111-2222-3333-4444-555555555555}"

typedef struct
{
    DWORD dwProcessId;
    HWND hwnd;
} FIND_DIALOG;

static BOOL CALLBACK FindDialogProc(HWND hwnd, LPARAM lParam)
{
    FIND_DIALOG *pFind = (FIND_DIALOG *)lParam;
    WCHAR szClass[16];
    DWORD dwProcessId = 0;

    GetWindowThreadProcessId(hwnd, &dwProcessId);
    if (dwProcessId != pFind->dwProcessId || !IsWindowVisible(hwnd))
        return TRUE;
    if (!GetClassNameW(hwnd, szClass, ARRAYSIZE(szClass)) || wcscmp(szClass, L"#32770"))
        return TRUE;
    pFind->hwnd = hwnd;
    return FALSE;
}

typedef struct
{
    HWND hwnd[2];
    UINT c;
} BUTTONS;

static BOOL CALLBACK FindButtonProc(HWND hwnd, LPARAM lParam)
{
    BUTTONS *pButtons = (BUTTONS *)lParam;
    WCHAR szClass[16];

    if (IsWindowVisible(hwnd) && GetClassNameW(hwnd, szClass, ARRAYSIZE(szClass)) && !_wcsicmp(szClass, L"Button"))
        pButtons->hwnd[pButtons->c++] = hwnd;
    return pButtons->c < ARRAYSIZE(pButtons->hwnd);
}

/* pszDialogs gets Q for a dialog with two buttons and E for others in a row */
static DWORD RunMsiexec(PCWSTR pszArgs, BOOL fYes, PSTR pszDialogs)
{
    WCHAR szCmd[MAX_PATH * 2], szSystem[MAX_PATH];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    FIND_DIALOG find;
    BUTTONS Buttons;
    CHAR chDialog;
    DWORD dwExit = 0xdeadbeef;
    UINT cDialogs = 0;
    int i;

    pszDialogs[0] = ANSI_NULL;
    GetSystemDirectoryW(szSystem, ARRAYSIZE(szSystem));
    StringCbPrintfW(szCmd, sizeof(szCmd), L"\"%s\\msiexec.exe\" %s", szSystem, pszArgs);
    if (!CreateProcessW(NULL, szCmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        ok(0, "CreateProcess failed with %lu\n", GetLastError());
        return dwExit;
    }
    for (i = 0; i < 150 && WaitForSingleObject(pi.hProcess, 100) == WAIT_TIMEOUT; i++)
    {
        find.dwProcessId = pi.dwProcessId;
        find.hwnd = NULL;
        EnumWindows(FindDialogProc, (LPARAM)&find);
        if (!find.hwnd)
            continue;
        Buttons.c = 0;
        EnumChildWindows(find.hwnd, FindButtonProc, (LPARAM)&Buttons);
        if (Buttons.c == 2)
            PostMessageW(Buttons.hwnd[fYes ? 0 : 1], BM_CLICK, 0, 0);
        else
            PostMessageW(find.hwnd, WM_COMMAND, IDOK, 0);
        if (!Buttons.c)
            continue;
        chDialog = Buttons.c == 2 ? 'Q' : 'E';
        if (cDialogs < 3 && (!cDialogs || pszDialogs[cDialogs - 1] != chDialog))
        {
            pszDialogs[cDialogs++] = chDialog;
            pszDialogs[cDialogs] = ANSI_NULL;
        }
    }
    if (WaitForSingleObject(pi.hProcess, 0) != WAIT_OBJECT_0)
    {
        ok(0, "%ls: msiexec did not exit\n", pszArgs);
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 5000);
    }
    GetExitCodeProcess(pi.hProcess, &dwExit);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return dwExit;
}

START_TEST(uninstall)
{
    static const struct
    {
        PCWSTR pszArgs;
        BOOL fYes;
        PCSTR pszDialogs;
        DWORD dwExit;
    } Tests[] =
    {
        { L"/x " UNKNOWN_PRODUCT, FALSE, "Q", ERROR_INSTALL_USEREXIT },
        { L"/x " UNKNOWN_PRODUCT, TRUE, "QE", ERROR_UNKNOWN_PRODUCT },
        { L"/uninstall " UNKNOWN_PRODUCT, FALSE, "Q", ERROR_INSTALL_USEREXIT },
        { L"/x " UNKNOWN_PRODUCT L" /norestart", FALSE, "Q", ERROR_INSTALL_USEREXIT },
        { L"/i " UNKNOWN_PRODUCT L" REMOVE=ALL", FALSE, "E", ERROR_UNKNOWN_PRODUCT },
        { L"/x " UNKNOWN_PRODUCT L" /qf", FALSE, "E", ERROR_UNKNOWN_PRODUCT },
        { L"/x " UNKNOWN_PRODUCT L" /qb", FALSE, "E", ERROR_UNKNOWN_PRODUCT },
        { L"/x " UNKNOWN_PRODUCT L" /passive", FALSE, "", ERROR_UNKNOWN_PRODUCT },
        { L"/x " UNKNOWN_PRODUCT L" /qn", FALSE, "", ERROR_UNKNOWN_PRODUCT },
    };
    CHAR szDialogs[4];
    DWORD dwExit;
    UINT i;

    for (i = 0; i < ARRAYSIZE(Tests); i++)
    {
        dwExit = RunMsiexec(Tests[i].pszArgs, Tests[i].fYes, szDialogs);
        ok(!strcmp(szDialogs, Tests[i].pszDialogs), "%ls: dialogs \"%s\", expected \"%s\"\n",
           Tests[i].pszArgs, szDialogs, Tests[i].pszDialogs);
        ok(dwExit == Tests[i].dwExit, "%ls: exit code %lu, expected %lu\n",
           Tests[i].pszArgs, dwExit, Tests[i].dwExit);
    }
}
