/*
 * PROJECT:     LiberNT Application Information Service
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Registration of a class asked for through the Elevation: moniker
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(appinfo);

/* Measured on Windows 11 26100: not elevatable (unregistered, HKCU only, Enabled missing) and
 * no displayable name; an in-proc class without a surrogate is "class not registered" */
#define CO_E_ELEVATION_DISABLED_  ((HRESULT)0x80080017L)
#define CO_E_MISSING_DISPLAYNAME_ ((HRESULT)0x80080015L)
#define REGDB_E_CLASSNOTREG_      ((HRESULT)0x80040154L)

static
BOOL
FormatClsid(
    _In_ const GUID *Clsid,
    _Out_writes_(39) PWSTR Text)
{
    return SUCCEEDED(StringCchPrintfW(Text, 39, L"{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
                                      Clsid->Data1, Clsid->Data2, Clsid->Data3, Clsid->Data4[0],
                                      Clsid->Data4[1], Clsid->Data4[2], Clsid->Data4[3], Clsid->Data4[4],
                                      Clsid->Data4[5], Clsid->Data4[6], Clsid->Data4[7]));
}

/* An AppID value names a key only as a braced GUID, as the native activator accepts it */
static
BOOL
ParseBracedGuid(
    _In_ PCWSTR Text,
    _Out_ GUID *Guid)
{
    WCHAR Inner[37];

    if (wcslen(Text) != 38 || Text[0] != L'{' || Text[37] != L'}' ||
        FAILED(StringCchCopyNW(Inner, _countof(Inner), Text + 1, 36)))
    {
        return FALSE;
    }
    return UuidFromStringW((RPC_WSTR)Inner, Guid) == RPC_S_OK;
}

/* A REG_SZ or REG_EXPAND_SZ default value, expanded against the service's (system) environment */
static
BOOL
ReadExpandedPath(
    _In_ HKEY hKey,
    _In_opt_ PCWSTR SubKey,
    _In_opt_ PCWSTR Value,
    _Out_writes_(Chars) PWSTR Path,
    _In_ DWORD Chars)
{
    WCHAR Raw[MAX_PATH + 512];
    DWORD Size = sizeof(Raw) - sizeof(WCHAR), Type, Length;

    ZeroMemory(Raw, sizeof(Raw));
    if (RegGetValueW(hKey, SubKey, Value, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, &Type, Raw, &Size) !=
        ERROR_SUCCESS || Raw[0] == UNICODE_NULL)
    {
        return FALSE;
    }
    if (Type != REG_EXPAND_SZ)
        return SUCCEEDED(StringCchCopyW(Path, Chars, Raw));
    Length = ExpandEnvironmentStringsW(Raw, Path, Chars);
    return Length != 0 && Length <= Chars;
}

/* An absolute path on a drive letter, nothing relative or UNC */
static
BOOL
IsAbsoluteDrivePath(
    _In_ PCWSTR Path)
{
    return ((Path[0] >= L'A' && Path[0] <= L'Z') || (Path[0] >= L'a' && Path[0] <= L'z')) &&
           Path[1] == L':' && Path[2] == L'\\';
}

/* "C:\dir\server.exe" args, or C:\dir\server.exe args. An unquoted path is taken up to the first
 * blank only when that part names an .exe; anything that would need guessing is refused. */
static
BOOL
SplitServerCommand(
    _In_ PCWSTR Command,
    _Out_writes_(MAX_PATH) PWSTR Path,
    _Out_writes_(ArgChars) PWSTR Arguments,
    _In_ DWORD ArgChars)
{
    PCWSTR Start = Command, End, Rest;
    SIZE_T Length;

    while (*Start == L' ' || *Start == L'\t')
        Start++;
    if (*Start == L'"')
    {
        Start++;
        End = wcschr(Start, L'"');
        if (End == NULL)
            return FALSE;
        Rest = End + 1;
    }
    else
    {
        End = Start;
        while (*End != UNICODE_NULL && *End != L' ' && *End != L'\t')
            End++;
        Rest = End;
        if (*End != UNICODE_NULL &&
            ((SIZE_T)(End - Start) < 4 || _wcsnicmp(End - 4, L".exe", 4) != 0))
        {
            return FALSE;
        }
    }
    Length = End - Start;
    if (Length == 0 || Length >= MAX_PATH)
        return FALSE;
    CopyMemory(Path, Start, Length * sizeof(WCHAR));
    Path[Length] = UNICODE_NULL;
    if (!IsAbsoluteDrivePath(Path))
        return FALSE;
    while (*Rest == L' ' || *Rest == L'\t')
        Rest++;
    return SUCCEEDED(StringCchCopyW(Arguments, ArgChars, Rest));
}

/* LocalizedString must be the indirect "@file,-id" form: Windows 11 refuses plain text with
 * HRESULT_FROM_WIN32(ERROR_INVALID_DATA) before any prompt. Without a byte count
 * RegLoadMUIStringW needs REG_MUI_STRING_TRUNCATE. */
static
HRESULT
ReadDisplayName(
    _In_ HKEY hClass,
    _Out_writes_(Chars) PWSTR Name,
    _In_ DWORD Chars)
{
    LSTATUS Error;

    Name[0] = UNICODE_NULL;
    Error = RegLoadMUIStringW(hClass, L"LocalizedString", Name, (Chars - 1) * sizeof(WCHAR), NULL,
                              REG_MUI_STRING_TRUNCATE, NULL);
    Name[Chars - 1] = UNICODE_NULL;
    if (Error == ERROR_INVALID_DATA)
    {
        Name[0] = UNICODE_NULL;
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }
    if (Error != ERROR_SUCCESS || Name[0] == UNICODE_NULL || Name[0] == L'@')
    {
        Name[0] = UNICODE_NULL;
        return CO_E_MISSING_DISPLAYNAME_;
    }
    return S_OK;
}

/* Resolves the class from HKLM only (never HKCR or the caller's hive), in the view the request
 * names. Every refusal uses the code Windows 11 returns for the same registration. */
HRESULT
ResolveElevatedClass(
    _In_ const GUID *Clsid,
    _In_ DWORD ClsCtx,
    _Out_ PELEVATED_CLASS Class)
{
    WCHAR Text[39], KeyPath[80], AppId[40], Command[MAX_PATH + 512];
    REGSAM View = (ClsCtx & CLSCTX_ACTIVATE_32_BIT_SERVER) ? KEY_WOW64_32KEY : KEY_WOW64_64KEY;
    HKEY hClass = NULL, hAppId = NULL;
    GUID AppIdGuid;
    DWORD Enabled = 0, Size, Type;
    HRESULT hr = CO_E_ELEVATION_DISABLED_;

    ZeroMemory(Class, sizeof(*Class));
    if (!FormatClsid(Clsid, Text) ||
        FAILED(StringCchPrintfW(KeyPath, _countof(KeyPath), L"SOFTWARE\\Classes\\CLSID\\%ls", Text)))
    {
        return E_INVALIDARG;
    }
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, KeyPath, 0, KEY_READ | View, &hClass) != ERROR_SUCCESS)
        return CO_E_ELEVATION_DISABLED_;

    Size = sizeof(Enabled);
    if (RegGetValueW(hClass, L"Elevation", L"Enabled", RRF_RT_REG_DWORD, &Type, &Enabled, &Size) != ERROR_SUCCESS ||
        Enabled != 1)
    {
        goto done;
    }

    hr = ReadDisplayName(hClass, Class->DisplayName, _countof(Class->DisplayName));
    if (FAILED(hr))
        goto done;
    /* consent takes the name as one quoted argument */
    for (Size = 0; Class->DisplayName[Size] != UNICODE_NULL; Size++)
    {
        if (Class->DisplayName[Size] == L'"')
            Class->DisplayName[Size] = L'\'';
    }

    /* Optional; consent falls back to the server's own icon */
    ReadExpandedPath(hClass, L"Elevation", L"IconReference", Class->IconReference, _countof(Class->IconReference));
    /* A quote in the reference would break the quoted argument consent is given */
    if (wcschr(Class->IconReference, L'"') != NULL)
        Class->IconReference[0] = UNICODE_NULL;

    hr = REGDB_E_CLASSNOTREG_;
    if (ReadExpandedPath(hClass, L"LocalServer32", NULL, Command, _countof(Command)))
    {
        if (SplitServerCommand(Command, Class->ServerPath, Class->Arguments, _countof(Class->Arguments)))
            hr = S_OK;
        else
            ERR("LocalServer32 of %S is not an absolute, unambiguous path\n", Text);
        goto done;
    }

    /* An in-proc class runs only in a surrogate its AppID names */
    if (!ReadExpandedPath(hClass, L"InprocServer32", NULL, Class->DllPath, _countof(Class->DllPath)) ||
        !IsAbsoluteDrivePath(Class->DllPath))
    {
        goto done;
    }
    Size = sizeof(AppId) - sizeof(WCHAR);
    ZeroMemory(AppId, sizeof(AppId));
    if (RegGetValueW(hClass, NULL, L"AppID", RRF_RT_REG_SZ, &Type, AppId, &Size) != ERROR_SUCCESS ||
        !ParseBracedGuid(AppId, &AppIdGuid) || !FormatClsid(&AppIdGuid, AppId) ||
        FAILED(StringCchPrintfW(KeyPath, _countof(KeyPath), L"SOFTWARE\\Classes\\AppID\\%ls", AppId)) ||
        RegOpenKeyExW(HKEY_LOCAL_MACHINE, KeyPath, 0, KEY_READ | View, &hAppId) != ERROR_SUCCESS)
    {
        goto done;
    }
    /* An empty value names the system surrogate; a missing one is not registered */
    {
        WCHAR Raw[MAX_PATH + 512];
        DWORD Length;

        Size = sizeof(Raw) - sizeof(WCHAR);
        ZeroMemory(Raw, sizeof(Raw));
        if (RegGetValueW(hAppId, NULL, L"DllSurrogate", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, &Type,
                         Raw, &Size) != ERROR_SUCCESS)
        {
            goto done;
        }
        Command[0] = UNICODE_NULL;
        if (Type == REG_EXPAND_SZ && Raw[0] != UNICODE_NULL)
        {
            Length = ExpandEnvironmentStringsW(Raw, Command, _countof(Command));
            if (Length == 0 || Length > _countof(Command))
                goto done;
        }
        else if (FAILED(StringCchCopyW(Command, _countof(Command), Raw)))
        {
            goto done;
        }
    }
    Class->Surrogate = TRUE;
    if (Command[0] == UNICODE_NULL)
    {
        /* The system surrogate of the requested bitness */
        UINT Length = (View == KEY_WOW64_32KEY) ? GetSystemWow64DirectoryW(Class->ServerPath, MAX_PATH)
                                                : GetSystemDirectoryW(Class->ServerPath, MAX_PATH);
        if (Length == 0 || Length >= MAX_PATH ||
            FAILED(StringCchCatW(Class->ServerPath, MAX_PATH, L"\\dllhost.exe")))
        {
            goto done;
        }
    }
    else if (!SplitServerCommand(Command, Class->ServerPath, Class->Arguments, _countof(Class->Arguments)))
    {
        ERR("DllSurrogate of %S is not an absolute, unambiguous path\n", Text);
        goto done;
    }
    Class->Arguments[0] = UNICODE_NULL;     /* the surrogate gets only /Processid */
    hr = S_OK;

done:
    if (hAppId != NULL)
        RegCloseKey(hAppId);
    RegCloseKey(hClass);
    if (FAILED(hr))
        ZeroMemory(Class, sizeof(*Class));
    return hr;
}

/* The command line the server is started with, rebuilt from the parsed registration */
HRESULT
BuildElevatedServerCommand(
    _In_ const GUID *Clsid,
    _In_ const ELEVATED_CLASS *Class,
    _In_ PCWSTR FinalServerPath,
    _Out_ PWSTR *CommandLine)
{
    WCHAR Text[39];
    SIZE_T Chars = wcslen(FinalServerPath) + wcslen(Class->Arguments) + 64;
    PWSTR Buffer;

    *CommandLine = NULL;
    if (!FormatClsid(Clsid, Text))
        return E_INVALIDARG;
    Buffer = HeapAlloc(GetProcessHeap(), 0, Chars * sizeof(WCHAR));
    if (Buffer == NULL)
        return E_OUTOFMEMORY;
    if (Class->Surrogate)
        StringCchPrintfW(Buffer, Chars, L"\"%ls\" /Processid:%ls", FinalServerPath, Text);
    else if (Class->Arguments[0] != UNICODE_NULL)
        StringCchPrintfW(Buffer, Chars, L"\"%ls\" %ls -Embedding", FinalServerPath, Class->Arguments);
    else
        StringCchPrintfW(Buffer, Chars, L"\"%ls\" -Embedding", FinalServerPath);
    *CommandLine = Buffer;
    return S_OK;
}
