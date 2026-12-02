/*
 * PROJECT:     LiberNT API Tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     An autoElevate image that reports how it was started
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <stdarg.h>
#include <wchar.h>
#include <windef.h>
#include <winbase.h>

/* Exit code bits: 1 not elevated, 2 the planted DLL loaded, 4 not in the system directory,
 * 8 a variable of the caller visible */
int
wmain(int argc, WCHAR **argv)
{
    WCHAR Current[MAX_PATH], System[MAX_PATH];
    DWORD Result = 0, Elevated = 0, Size, Length;
    HANDLE hToken;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken))
    {
        Result |= 1;
    }
    else
    {
        if (!GetTokenInformation(hToken, TokenElevation, &Elevated, sizeof(Elevated), &Size) || !Elevated)
            Result |= 1;
        CloseHandle(hToken);
    }

    if (LoadLibraryW(L"lntplant.dll") != NULL)
        Result |= 2;

    Length = GetCurrentDirectoryW(MAX_PATH, Current);
    if (Length > 3 && Length < MAX_PATH && Current[Length - 1] == L'\\')
        Current[Length - 1] = UNICODE_NULL;
    if (Length == 0 || Length >= MAX_PATH || !GetSystemDirectoryW(System, MAX_PATH) || _wcsicmp(Current, System) != 0)
        Result |= 4;

    if (GetEnvironmentVariableW(L"LNT_ELEVATION_TEST", NULL, 0) != 0)
        Result |= 8;

    return (int)Result;
}
