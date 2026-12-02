/*
 * PROJECT:     Orosi
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     netplwiz.exe: opens the User Accounts dialog of netplwiz.dll
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <strsafe.h>

typedef VOID (WINAPI *PUSERS_RUN_DLL_W)(HWND, HINSTANCE, LPWSTR, INT);

INT
WINAPI
wWinMain(
    _In_ HINSTANCE hInstance,
    _In_opt_ HINSTANCE hPrevInstance,
    _In_ LPWSTR lpCmdLine,
    _In_ INT nCmdShow)
{
    WCHAR Path[MAX_PATH];
    UINT Length;
    HMODULE Module;
    PUSERS_RUN_DLL_W UsersRunDllW;

    UNREFERENCED_PARAMETER(hInstance);
    UNREFERENCED_PARAMETER(hPrevInstance);

    /* Load the DLL from the system directory only, as Windows does */
    Length = GetSystemDirectoryW(Path, ARRAYSIZE(Path));
    if (Length == 0 || Length >= ARRAYSIZE(Path) ||
        FAILED(StringCchCatW(Path, ARRAYSIZE(Path), L"\\netplwiz.dll")))
    {
        return ERROR_PATH_NOT_FOUND;
    }

    Module = LoadLibraryW(Path);
    if (Module == NULL)
        return GetLastError();

    UsersRunDllW = (PUSERS_RUN_DLL_W)GetProcAddress(Module, "UsersRunDllW");
    if (UsersRunDllW == NULL)
    {
        FreeLibrary(Module);
        return ERROR_PROC_NOT_FOUND;
    }

    UsersRunDllW(NULL, Module, lpCmdLine, nCmdShow);

    FreeLibrary(Module);
    return 0;
}
